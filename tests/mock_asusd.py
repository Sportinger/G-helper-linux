#!/usr/bin/env python3
"""Stand-in for asusd on a private bus, so tests never touch the hardware.

Follows asusd 6.5: fan curves are stored per profile, power limits per profile
and power source; limits can only be written while tuning is enabled, and
tuning needs an enabled fan curve.
"""
import sys

import dbus
import dbus.mainloop.glib
import dbus.service
from gi.repository import GLib

SERVICE = "xyz.ljones.Asusd"
PROPS = "org.freedesktop.DBus.Properties"
PLATFORM = "xyz.ljones.Platform"
FANS = "xyz.ljones.FanCurves"
ARMOURY = "xyz.ljones.AsusArmoury"
CONTROL = "test.Control"
BALANCED, PERFORMANCE, QUIET = 0, 1, 2


def failed(text):
    return dbus.exceptions.DBusException(text, name="org.freedesktop.DBus.Error.Failed")


def curve(base):
    pwm = [0, 0, base, base, base + 40, base + 80, base + 120, 255]
    temp = [40, 50, 60, 65, 70, 75, 80, 90]
    return pwm, temp


class State:
    def __init__(self):
        self.profile = BALANCED
        self.on_ac = True
        self.charge = 70
        self.writes = []
        self.reject_profile = False
        self.fans = {}
        for profile, base in ((QUIET, 10), (BALANCED, 30), (PERFORMANCE, 60)):
            self.fans[profile] = {name: [*curve(base + extra), True]
                                  for name, extra in (("CPU", 0), ("GPU", 5))}
        self.tuning = {}   # (on_ac, profile) -> {"enabled": bool, "group": {}}

    def tune(self):
        return self.tuning.setdefault((self.on_ac, self.profile), {"enabled": False, "group": {}})


class Platform(dbus.service.Object):
    def __init__(self, bus, state):
        super().__init__(bus, "/xyz/ljones")
        self.state = state
        self.attributes = []

    @dbus.service.signal(PROPS, signature="sa{sv}as")
    def PropertiesChanged(self, interface, changed, invalidated):
        pass

    def set_profile(self, profile):
        self.state.profile = int(profile)
        self.PropertiesChanged(PLATFORM, {"PlatformProfile": dbus.UInt32(profile)}, [])

    @dbus.service.method(PROPS, in_signature="ss", out_signature="v")
    def Get(self, interface, name):
        s = self.state
        values = {
            "PlatformProfile": dbus.UInt32(s.profile),
            "PlatformProfileChoices": dbus.Array([QUIET, BALANCED, PERFORMANCE], signature="u"),
            "ChargeControlEndThreshold": dbus.Byte(s.charge),
            "EnablePptGroup": dbus.Boolean(s.tune()["enabled"]),
        }
        if name not in values:
            raise failed("no property " + name)
        return values[name]

    @dbus.service.method(PROPS, in_signature="ssv")
    def Set(self, interface, name, value):
        s = self.state
        s.writes.append(name)
        if name == "PlatformProfile":
            if s.reject_profile:
                raise failed("profile rejected")
            self.set_profile(value)
        elif name == "EnablePptGroup":
            if value and not any(f[2] for f in s.fans[s.profile].values()):
                raise failed("Custom fan curve is required to enable profile tuning")
            s.tune()["enabled"] = bool(value)
            self.PropertiesChanged(PLATFORM, {"EnablePptGroup": dbus.Boolean(value)}, [])
        elif name == "ChargeControlEndThreshold":
            s.charge = int(value)
        else:
            raise failed("no property " + name)

    @dbus.service.method(FANS, in_signature="u", out_signature="a(s(yyyyyyyy)(yyyyyyyy)b)")
    def FanCurveData(self, profile):
        return [(name, tuple(pwm), tuple(temp), on)
                for name, (pwm, temp, on) in self.state.fans[int(profile)].items()]

    @dbus.service.method(FANS, in_signature="u(s(yyyyyyyy)(yyyyyyyy)b)")
    def SetFanCurve(self, profile, data):
        name, pwm, temp, on = data
        pwm, temp = [int(v) for v in pwm], [int(v) for v in temp]
        if pwm != sorted(pwm) or temp != sorted(temp):
            raise failed("curve must not decrease")
        self.state.writes.append("SetFanCurve")
        self.state.fans[int(profile)][str(name)] = [pwm, temp, bool(on)]

    @dbus.service.method(FANS, in_signature="ub")
    def SetFanCurvesEnabled(self, profile, on):
        for fan in self.state.fans[int(profile)].values():
            fan[2] = bool(on)

    @dbus.service.method(FANS, in_signature="u")
    def SetCurvesToDefaults(self, profile):
        # asusd switches to the profile and back to read its factory curve
        active = self.state.profile
        self.set_profile(profile)
        for fan in self.state.fans[int(profile)].values():
            fan[0], fan[1] = curve(99)
        self.set_profile(active)

    # --- What a user or the hardware does behind the app's back ---

    @dbus.service.method(CONTROL, in_signature="u")
    def PressFnF5(self, profile):
        self.set_profile(profile)

    @dbus.service.method(CONTROL, in_signature="b")
    def SetAc(self, on_ac):
        self.state.on_ac = bool(on_ac)
        self.PropertiesChanged(PLATFORM, {"EnablePptGroup": dbus.Boolean(self.state.tune()["enabled"])}, [])

    @dbus.service.method(CONTROL, in_signature="b")
    def RejectProfile(self, reject):
        self.state.reject_profile = bool(reject)

    @dbus.service.method(CONTROL, out_signature="as")
    def TakeWrites(self):
        writes, self.state.writes = self.state.writes, []
        return dbus.Array(writes, signature="s")


class Attribute(dbus.service.Object):
    def __init__(self, bus, state, name, ac, battery):
        super().__init__(bus, "/xyz/ljones/asus_armoury/" + name)
        self.state, self.name, self.ranges = state, name, {True: ac, False: battery}

    @dbus.service.method(PROPS, in_signature="s", out_signature="a{sv}")
    def GetAll(self, interface):
        low, high = self.ranges[self.state.on_ac]
        tune = self.state.tune()
        value = tune["group"].get(self.name, high) if tune["enabled"] else high
        return {"CurrentValue": dbus.Int32(value), "MinValue": dbus.Int32(low), "MaxValue": dbus.Int32(high)}

    @dbus.service.method(PROPS, in_signature="ssv")
    def Set(self, interface, name, value):
        tune = self.state.tune()
        low, high = self.ranges[self.state.on_ac]
        if not tune["enabled"]:
            raise failed("tuning is disabled")
        if not low <= value <= high:
            raise failed("out of range")
        self.state.writes.append(self.name)
        tune["group"][self.name] = int(value)


def main():
    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    bus = dbus.SystemBus()
    state = State()
    objects = [Platform(bus, state)]
    for name, ac, battery in (("ppt_pl1_spl", (15, 80), (15, 35)), ("ppt_pl2_sppt", (25, 80), (25, 35)),
                              ("ppt_pl3_fppt", (35, 80), (35, 65)), ("nv_tgp", (80, 95), (0, 0)),
                              ("nv_temp_target", (75, 87), (75, 87))):
        objects.append(Attribute(bus, state, name, ac, battery))
    objects.append(dbus.service.BusName(SERVICE, bus))
    print("ready", flush=True)
    GLib.MainLoop().run()


if __name__ == "__main__":
    sys.exit(main())

# Architecture

Qt 6 / QML application that talks to `asusd` (asusctl) over the system D-Bus and reads sensors from sysfs.

## Layers

| Folder | Content |
|---|---|
| `src/dbus` | `AsusdClient` (all calls to asusd), `DBusWatcher` (is asusd running?), `SuperGfxClient` (fallback for GPU modes) |
| `src/controllers` | Objects used by QML: `ModeController`, `GpuController`, `GpuAppManager`, `BatteryController`, `AuraController`, `SlashController`, `SystemMonitor` |
| `src/core` | Settings, power supply, single instance, desktop entries |
| `src/tray` | Tray icon (StatusNotifierItem only; XEmbed icons have crashed GNOME Shell) |
| `qml` | `Main.qml` (main window), `dialogs/TuningWindow.qml` (fan and power presets), `components` |
| `tests` | Tests and a stand-in for asusd |

## Modes and presets

- A **fan preset** is a pair of curves (CPU, GPU), or "Automatic" for firmware control.
- A **power preset** is a base profile (Quiet, Balanced, Performance) plus optional limits, separately for charger and battery.
- A **mode** (Silent, Balanced, Turbo) points to one fan preset and one power preset. Every other combination is **Custom**.
- The main window and the tray switch. The editor (`TuningWindow.qml`) changes presets and the presets of the modes in
  place and never switches; changes only reach the laptop at once if the preset is in use.

asusd stores only one curve per platform profile. The presets therefore live in the settings of the app, and the selected
one is written into the slot of the active profile. The slots of the other profiles always hold the fans of the mode that
uses the profile. That way Fn+F5, which only switches the profile, leads to a complete mode.

`ModeController.checkHardware()` reads the curves back from the kernel (`asus_custom_fan_curve` in hwmon).

Limits are stored by asusd per profile and power source. They need an enabled fan curve and are written only while
`EnablePptGroup` is on.

Profile numbers differ: asusd uses Balanced 0, Performance 1, Quiet 2; the app uses Silent 0, Balanced 1, Turbo 2.

## GPU modes

`dgpu_disable` and `gpu_mux_mode` are queued by asusd and applied at shutdown, so a change needs a restart.
In Standard mode the driver can cut the power of the idle dGPU (runtime D3). `SystemMonitor.dgpuPowered` reads the PCI
power state, because "suspended" alone does not prove that the GPU is without power.

## NVIDIA only on demand

A running process can't change its GPU, and a global environment variable would also hide NVIDIA from programs started
in terminals. `GpuAppManager` therefore reacts to apps it finds on the dGPU and writes a copy of their launcher to
`~/.local/share/applications` that starts them with Mesa only (`X-GHelper-iGPU`, automatic ones also `X-GHelper-Auto`).
An existing launcher of the user is backed up and restored when the rule goes away. Copies are refreshed at start.
Only apps that were really started through a launcher are pinned automatically. Programs that are started some other way,
for example by a script, are not covered.

## Load

`SystemMonitor` and `BatteryController` poll every second only while the window is visible. Hidden, only the power
source is checked every 5 s and, in on-demand mode, the users of an awake dGPU once a minute. asusd is watched through D-Bus signals, without polling.

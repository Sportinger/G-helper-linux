#!/bin/sh
# Usage: private_bus.sh gnome_sandbox.sh <g-helper-linux> [wayland|xcb]
# Starts an invisible GNOME Shell of its own (own bus, runtime dir, settings and
# a mock of asusd), runs the app in it and checks that the shell survives and
# the tray icon appears. The real desktop session is not involved.
app=$1
platform=${2:-wayland}
here=$(dirname "$(readlink -f "$0")")
tmp=$(mktemp -d)
mkdir -m 700 "$tmp/run"
export HOME="$tmp" XDG_RUNTIME_DIR="$tmp/run" XDG_CONFIG_HOME="$tmp/config" XDG_DATA_HOME="$tmp/data" XDG_CACHE_HOME="$tmp/cache"
export XDG_CURRENT_DESKTOP=ubuntu:GNOME GSETTINGS_BACKEND=keyfile
unset DISPLAY WAYLAND_DISPLAY XAUTHORITY XDG_SESSION_ID GNOME_SETUP_DISPLAY

# The desktop icons extension kills every process of its kind on the machine at
# start, including the one of the real session (the desktop flickers).
mkdir -p "$XDG_CONFIG_HOME/glib-2.0/settings"
extension=g-helper-linux@sportinger.github.io
mkdir -p "$XDG_DATA_HOME/gnome-shell/extensions"
cp -r "$here/../desktop/gnome-extension/$extension" "$XDG_DATA_HOME/gnome-shell/extensions/"
printf "[org/gnome/shell]\ndisabled-extensions=['ding@rastersoft.com']\nenabled-extensions=['$extension']\n" > "$XDG_CONFIG_HOME/glib-2.0/settings/keyfile"
[ "$(gsettings get org.gnome.shell disabled-extensions)" = "['ding@rastersoft.com']" ] || { echo "FAIL: settings not isolated"; exit 1; }

python3 "$here/mock_asusd.py" >/dev/null & mock=$!
gnome-shell --headless --unsafe-mode --mode=ubuntu --virtual-monitor 1280x800 --wayland-display sandbox-0 >"$tmp/shell.log" 2>&1 & shell=$!
trap 'kill $first $second $mock $shell 2>/dev/null; sleep 1; kill -9 $shell 2>/dev/null; rm -rf "$tmp"' EXIT

property() {
    gdbus call --session -d org.kde.StatusNotifierWatcher -o /StatusNotifierWatcher \
        -m org.freedesktop.DBus.Properties.Get org.kde.StatusNotifierWatcher "$1" 2>/dev/null
}
fail() { echo "FAIL: $1"; tail -25 "$tmp/shell.log"; [ -f "$tmp/app.log" ] && tail -8 "$tmp/app.log"; exit 1; }
start_app() {
    WAYLAND_DISPLAY=sandbox-0 DISPLAY=$display XAUTHORITY=$(ls "$XDG_RUNTIME_DIR"/.mutter-Xwaylandauth.* 2>/dev/null | head -1) \
        QT_QPA_PLATFORM=$platform "$app" "$@" >>"$tmp/app.log" 2>&1 &
}

# Runs JavaScript in the shell under test
js() {
    gdbus call --session -d org.gnome.Shell -o /org/gnome/Shell -m org.gnome.Shell.Eval "$1" 2>&1
}
find_main="global.get_window_actors().map(a => a.meta_window).find(w => w.get_title()?.startsWith('G-Helper'))"
click() {   # 1 = left, 3 = right button on the tray icon
    js "{
        const {Clutter, GLib} = imports.gi;
        globalThis.testPointer ??= global.stage.context.get_backend().get_default_seat()
            .create_virtual_device(Clutter.InputDeviceType.POINTER_DEVICE);
        const icon = Object.values(Main.panel.statusArea).find(i => i._indicator?.id === 'G-Helper Linux');
        const [x, y] = icon.get_transformed_position(), [w, h] = icon.get_transformed_size();
        const now = () => GLib.get_monotonic_time();
        testPointer.notify_absolute_motion(now(), x + w / 2, y + h / 2);
        testPointer.notify_button(now(), $1 === 1 ? Clutter.BUTTON_PRIMARY : Clutter.BUTTON_SECONDARY, Clutter.ButtonState.PRESSED);
        testPointer.notify_button(now(), $1 === 1 ? Clutter.BUTTON_PRIMARY : Clutter.BUTTON_SECONDARY, Clutter.ButtonState.RELEASED);
    }" >>"$tmp/js.log"
    sleep 1.5
}
# "menu:<open> window:<gap right>,<gap top>,<focused>", window:none if hidden
state() {
    js "(() => {
        const icon = Object.values(Main.panel.statusArea).find(i => /g-helper/i.test(i._indicator?.id));
        const w = global.get_window_actors().map(a => a.meta_window).find(w => w.get_title()?.startsWith('G-Helper'));
        const f = w?.get_frame_rect(), a = w?.get_work_area_for_monitor(Main.layoutManager.primaryIndex);
        return 'menu:' + icon?.menu.isOpen + ' window:' + (w ? [a.x + a.width - f.x - f.width, f.y - a.y, w.has_focus()] : 'none');
    })()"
}
expect() {   # step, state
    now=$(state)
    case $now in *"$2"*) ;; *) cat "$tmp/js.log"; fail "$1: expected $2, got $now";; esac
}

i=0
until [ -S "$XDG_RUNTIME_DIR/sandbox-0" ]; do
    i=$((i + 1)); [ $i -gt 100 ] && fail "GNOME Shell did not start"
    sleep 0.1
done
sleep 0.5
display=$(sed -n 's/.*public X11 display \(:[0-9]*\).*/\1/p' "$tmp/shell.log" | head -1)

# As at login: possibly before the tray extension is ready
start_app --minimized; first=$!
sleep 9
kill -0 $shell 2>/dev/null || fail "GNOME Shell crashed"
kill -0 $first 2>/dev/null || fail "the app is gone"
property RegisteredStatusNotifierItems | grep -q StatusNotifierItem || fail "no tray icon"

if [ "$platform" = wayland ]; then
    expect "start hidden" "menu:false window:none"
    click 1; expect "left click opens the window" "menu:false window:12,12,true"
    # The "Edit" button; the editor belongs to the left: <gap>,<same top>
    js "{
        const {Clutter, GLib} = imports.gi;
        const f = $find_main.get_frame_rect(), now = () => GLib.get_monotonic_time();
        testPointer.notify_absolute_motion(now(), f.x + 414, f.y + 183);
        testPointer.notify_button(now(), Clutter.BUTTON_PRIMARY, Clutter.ButtonState.PRESSED);
        testPointer.notify_button(now(), Clutter.BUTTON_PRIMARY, Clutter.ButtonState.RELEASED);
    }" >>"$tmp/js.log"
    sleep 2
    editor=$(js "(() => {
        const m = $find_main.get_frame_rect();
        const e = global.get_window_actors().map(a => a.meta_window).find(w => w.get_title()?.startsWith('Modes'))?.get_frame_rect();
        return e ? 'editor:' + [m.x - e.x - e.width, e.y - m.y] : 'no editor';
    })()")
    case $editor in *"editor:12,0"*) ;; *) cat "$tmp/js.log"; fail "editor on the left: got $editor";; esac
    js "global.get_window_actors().map(a => a.meta_window).find(w => w.get_title()?.startsWith('Modes')).delete(global.get_current_time())" >/dev/null
    sleep 1
    js "$find_main.activate(global.get_current_time())" >/dev/null
    sleep 0.5
    js "global.get_window_actors().map(a => a.meta_window).find(w => w.get_title()?.startsWith('G-Helper')).move_frame(true, 100, 100)" >/dev/null
    click 1; expect "left click hides it" "menu:false window:none"
    click 1; expect "back in the corner" "menu:false window:12,12,true"
    click 1
    click 3; expect "right click opens the menu" "menu:true window:none"
    click 3; expect "and closes it" "menu:false"
fi

# Second start shows the window, then the app ends and comes back
start_app; second=$!
sleep 2
kill -0 $second 2>/dev/null && fail "second instance still running"
kill $first; sleep 1
start_app; first=$!
sleep 4
kill -0 $shell 2>/dev/null || fail "GNOME Shell crashed on restart of the app"
property RegisteredStatusNotifierItems | grep -q StatusNotifierItem || fail "no tray icon after restart"
echo "OK ($platform)"

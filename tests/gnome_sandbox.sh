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
printf "[org/gnome/shell]\ndisabled-extensions=['ding@rastersoft.com']\n" > "$XDG_CONFIG_HOME/glib-2.0/settings/keyfile"
[ "$(gsettings get org.gnome.shell disabled-extensions)" = "['ding@rastersoft.com']" ] || { echo "FAIL: settings not isolated"; exit 1; }

python3 "$here/mock_asusd.py" >/dev/null & mock=$!
gnome-shell --headless --mode=ubuntu --virtual-monitor 1280x800 --wayland-display sandbox-0 >"$tmp/shell.log" 2>&1 & shell=$!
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

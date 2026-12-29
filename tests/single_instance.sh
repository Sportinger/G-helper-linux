#!/bin/sh
# Usage: private_bus.sh single_instance.sh <g-helper-linux>
# A second start must exit at once and leave the first one running.
app=$1
XDG_CONFIG_HOME=$(mktemp -d)
QT_QPA_PLATFORM=offscreen
QT_QUICK_BACKEND=software
export XDG_CONFIG_HOME QT_QPA_PLATFORM QT_QUICK_BACKEND

"$app" & first=$!
trap 'kill $first 2>/dev/null; rm -r "$XDG_CONFIG_HOME"' EXIT
i=0
until gdbus introspect --session -d io.github.sportinger.GHelperLinux -o /io/github/sportinger/GHelperLinux 2>/dev/null | grep -q Activate; do
    i=$((i + 1)); [ $i -gt 50 ] && { echo "first instance did not start"; exit 1; }
    sleep 0.1
done
timeout 10 "$app" || { echo "second instance did not exit cleanly"; exit 1; }
kill -0 $first || { echo "first instance is gone"; exit 1; }

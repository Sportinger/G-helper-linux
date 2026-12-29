#!/bin/sh
# Runs a command on a private D-Bus that also stands in for the system bus
exec dbus-run-session -- sh -c 'DBUS_SYSTEM_BUS_ADDRESS="$DBUS_SESSION_BUS_ADDRESS" exec "$@"' sh "$@"

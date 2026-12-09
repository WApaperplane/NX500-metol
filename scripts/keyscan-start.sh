#!/bin/sh
# Experimental standalone entry point. Not connected to init.sh yet.
# A supervisor retains the lock while its child is alive.
D=${NXWA_KEYSCAN_ROOT:-/opt/usr/nx-ks}
LOCK=${NXWA_KEYSCAN_LOCK:-/tmp/nxwa-keyscan-start.lock}
BB=$D/busybox
[ -x "$BB" ] && [ -x "$D/keyscan" ] || { echo 'ERROR missing executable'; exit 1; }
exec 9>>"$LOCK" || { echo 'ERROR lock unavailable'; exit 1; }
"$BB" flock -n 9 || { echo 'BUSY start already in progress'; exit 2; }
running=$("$BB" pidof keyscan 2>/dev/null)
rc=$?
if [ "$rc" -eq 0 ] && [ -n "$running" ]; then
    echo 'ALREADY_RUNNING'
    exit 0
fi
[ "$rc" -eq 1 ] || { echo 'ERROR pidof unavailable or ambiguous'; exit 1; }
pidfile=$("$BB" mktemp "${LOCK}.pid.XXXXXX") || { echo 'ERROR cannot create pid handoff'; exit 1; }
trap 'rm -f "$pidfile"' EXIT HUP INT TERM
# The supervisor owns fd 9 until wait completes, including when observation times
# out. keyscan itself does not inherit the descriptor.
(
    nice -n +15 "$D/keyscan" /dev/event0 /dev/event1 "$D/" 9>&- &
    child=$!
    printf '%s\n' "$child" > "$pidfile"
    wait "$child"
) >/dev/null 2>&1 &
supervisor=$!
child=''
attempt=0
while [ "$attempt" -lt 3 ]; do
    if [ -z "$child" ] && [ -s "$pidfile" ]; then
        IFS= read -r child < "$pidfile"
        case "$child" in ''|*[!0-9]*) echo 'ERROR invalid child PID'; exit 1 ;; esac
    fi
    running=$("$BB" pidof keyscan 2>/dev/null)
    rc=$?
    if [ "$rc" -eq 0 ]; then
        for pid in $running; do
            if [ -n "$child" ] && [ "$pid" = "$child" ]; then
                echo "STARTED pid=$child"
                exit 0
            fi
        done
        [ -n "$running" ] || { echo 'ERROR pidof returned no PIDs'; exit 1; }
    elif [ "$rc" -ne 1 ]; then
        echo 'ERROR pidof unavailable'
        exit 1
    fi
    kill -0 "$supervisor" 2>/dev/null || break
    sleep 1
    attempt=$((attempt + 1))
done
echo 'ERROR keyscan did not become observable'
exit 1

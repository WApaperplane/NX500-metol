#!/bin/sh
# Passive timing marker for evaluating a candidate boot hook. Never install a hook.
# The optional paths are for offline fixtures; production callers use defaults.
case "${1-}" in
    pre_app|post_app|resume) phase=$1 ;;
    *) echo 'usage: boot_marker.sh pre_app|post_app|resume' >&2; exit 2 ;;
esac
[ "$#" -eq 1 ] || exit 2
proc=${NXWA_MARKER_PROC:-/proc}
log=${NXWA_MARKER_LOG:-/tmp/nxwa-boot-marker.log}
boot_id=$(cat "$proc/sys/kernel/random/boot_id" 2>/dev/null) || boot_id=unavailable
uptime=$(cut -d ' ' -f 1 "$proc/uptime" 2>/dev/null) || uptime=unavailable
case "$boot_id" in ''|*[!a-zA-Z0-9-]*) boot_id=unavailable ;; esac
case "$uptime" in ''|*[!0-9.]*) uptime=unavailable ;; esac
printf 'NXWA_BOOT_MARKER_V1 phase=%s boot_id=%s uptime=%s\n' "$phase" "$boot_id" "$uptime" >> "$log" || exit 1

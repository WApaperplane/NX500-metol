#!/bin/sh
# Read-only one-shot collector. Redirect stdout externally; never restart services.
# The two overrides are for offline fixtures only.
root=${NXWA_PROBE_ROOT:-}
ctl=${NXWA_PROBE_SYSTEMCTL:-systemctl}
section() { printf '\n@@ %s\n' "$1"; }
readfile() {
    if [ -r "$1" ]; then cat "$1"; printf '\n'; else printf '<unavailable>\n'; fi
}
showunit() {
    section "$1"
    if ! command -v timeout >/dev/null 2>&1; then
        echo '<unavailable: timeout command missing>'
        return
    fi
    timeout 5 "$ctl" show "$1" -p LoadState -p ActiveState -p SubState \
        -p NeedDaemonReload -p FragmentPath -p DropInPaths -p ExecStart \
        -p ExecStartPre -p Wants -p After -p Triggers -p TriggeredBy 2>&1
    rc=$?
    printf 'collector_rc=%s\n' "$rc"
}
echo NXWA_BOOT_STATE_V1
section boot_id; readfile "$root/proc/sys/kernel/random/boot_id"
section uptime; readfile "$root/proc/uptime"
section bootmode; readfile "$root/sys/power/bootmode"
section hib_post_marker; readfile "$root/tmp/.hib_post"
section app_processes
count=0; inaccessible=0
for process in "$root"/proc/[0-9]*; do
    [ -d "$process" ] || continue
    exe=$(readlink "$process/exe" 2>/dev/null) || { inaccessible=$((inaccessible + 1)); continue; }
    case "$exe" in
        */di-camera-app|*/di-camera-app\ \(deleted\))
            count=$((count + 1))
            printf 'pid=%s exe=%s\n' "${process##*/}" "$exe"
            readfile "$process/stat"
            ;;
    esac
done
printf 'app_count=%s\n' "$count"
printf 'unreadable_exe_count=%s\n' "$inaccessible"
section keyscan_processes
count=0; inaccessible=0
for process in "$root"/proc/[0-9]*; do
    [ -d "$process" ] || continue
    exe=$(readlink "$process/exe" 2>/dev/null) || { inaccessible=$((inaccessible + 1)); continue; }
    case "$exe" in
        */keyscan|*/keyscan\ \(deleted\))
            count=$((count + 1))
            printf 'pid=%s exe=%s\n' "${process##*/}" "$exe"
            readfile "$process/stat"
            ;;
    esac
done
printf 'keyscan_count=%s\n' "$count"
printf 'unreadable_exe_count=%s\n' "$inaccessible"
section app_unit_on_disk
readfile "$root/usr/lib/systemd/system/di-camera-app.service"
section hib_post_unit_on_disk
readfile "$root/usr/lib/systemd/system/hib_post.service"
showunit di-camera-app.service
showunit hib_post.path
showunit hib_post.service
section end

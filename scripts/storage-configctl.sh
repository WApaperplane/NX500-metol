#!/bin/sh
# Explicit configuration writer. Does not import assets or change camera state.
D=${NXWA_STORAGE_ROOT:-/opt/usr/nx-ks}
DATA=${NXWA_DATA_ROOT:-/opt/usr/nxwa-data}
BB=$D/busybox
[ "$#" -eq 3 ] && [ "$1" = set ] || { echo 'usage: storage-configctl.sh set sd|internal sd|auto|internal' >&2; exit 2; }
case "$2" in sd|internal) ;; *) echo 'ERR invalid LUT mode' >&2; exit 2 ;; esac
case "$3" in sd|auto|internal) ;; *) echo 'ERR invalid FilmLab mode' >&2; exit 2 ;; esac
[ -x "$BB" ] || { echo 'ERR missing busybox' >&2; exit 1; }
mkdir -p "$DATA" || exit 1
exec 9>>"$DATA/storage.conf.lock" || exit 1
"$BB" flock -n 9 || { echo 'ERR storage config busy' >&2; exit 1; }
# Coordinate with the LUT engine before inspecting its active backend. A saved
# selection cannot invalidate an A18/registry recovery point in this boot.
ram=${NX_RAM:-/tmp/nx}
mkdir -p "$ram/lut" || exit 1
exec 8>>"$ram/lut/lut.lock" || exit 1
"$BB" flock -n 8 || { echo 'ERR LUT operation in progress' >&2; exit 1; }
pin=$ram/lut/backup-mode
if [ -f "$pin" ]; then
    IFS= read -r active < "$pin" || { echo 'ERR invalid LUT session' >&2; exit 1; }
    case "$active" in sd|internal) ;; *) echo 'ERR invalid LUT session' >&2; exit 1 ;; esac
elif [ -f "$ram/lut/ready" ] || [ -f "$ram/lut/current" ] || [ -f "$ram/lut/a18_orig.bin" ]; then
    active=sd
else
    active=
fi
if [ -n "$active" ] && [ "$active" != "$2" ]; then
    echo 'ERR LUT backup mode is pinned for this boot' >&2
    exit 1
fi
file=$DATA/storage.conf
[ ! -L "$file" ] && [ ! -d "$file" ] || { echo 'ERR unsafe storage config target' >&2; exit 1; }
tmp=$("$BB" mktemp "$DATA/.storage-conf.XXXXXX") || exit 1
trap 'rm -f "$tmp"' EXIT HUP INT TERM
printf 'LUT_STORAGE=%s\nFILMLAB_STORAGE=%s\n' "$2" "$3" > "$tmp" || exit 1
"$BB" sync || exit 1
mv -f "$tmp" "$file" || exit 1
"$BB" sync || { echo 'ERR config written but final sync failed' >&2; exit 1; }
echo 'OK storage configuration saved'

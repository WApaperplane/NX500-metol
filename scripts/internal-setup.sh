#!/bin/sh
# Explicit preparation only. No firmware writes, process control or restarts.
D=${NXWA_STORAGE_ROOT:-/opt/usr/nx-ks}
DATA=${NXWA_DATA_ROOT:-/opt/usr/nxwa-data}
SRC=${NXWA_LUT_SOURCE:-/mnt/mmc/looks}
VERSION=${NXWA_VERSION_FILE:-/etc/version.info}
MOUNTS=${FILMLAB_MOUNTS:-/proc/mounts}
BB=$D/busybox
case "${1:-}" in check|prepare) action=$1 ;; *) echo 'usage: internal-setup.sh check|prepare' >&2; exit 2 ;; esac
[ "$#" -eq 1 ] || exit 2
[ -x "$BB" ] || { echo 'ERROR missing busybox'; exit 1; }
for f in filmlab-internal-init.sh lut-internal-import.sh storage-configctl.sh storage-config.sh filmlab.sh lut.sh nxui.sh; do
    [ -r "$D/$f" ] || { echo "ERROR missing $f"; exit 1; }
done
[ -x "$D/lut/nx_regtabwrite.arm" ] && [ -x "$D/lut/nx_slotwrite.arm" ] && [ -x "$D/nxui/nxui.arm" ] || {
    echo 'ERROR required runtime binaries unavailable'; exit 1;
}
model=0; firmware=0
[ -r "$VERSION" ] || { echo 'ERROR model unavailable'; exit 1; }
while IFS= read -r line; do
    [ "$line" = NX500 ] && model=1
    [ "$line" = 1.12 ] && firmware=1
done < "$VERSION"
[ "$model" = 1 ] && [ "$firmware" = 1 ] || { echo 'ERROR unsupported camera or firmware'; exit 1; }
paths=$("$D/lut/nx_regtabwrite.arm" backup-paths --internal 2>/dev/null) || { echo 'ERROR LUT writer lacks internal backup support'; exit 1; }
printf '%s\n' "$paths" | "$BB" awk \
    '$0 == "/opt/usr/nxwa-data/lut/backup/still6_orig.bin" {s=1}
     $0 == "/opt/usr/nxwa-data/lut/backup/bv12_orig.bin" {b=1}
     END {exit !(s && b)}' || { echo 'ERROR LUT writer backup paths mismatch'; exit 1; }
[ -r "$MOUNTS" ] || { echo 'ERROR mount table unavailable'; exit 1; }
mounted=0
while read -r device target rest; do
    case "$target" in /mnt/mmc|/opt/storage/sdcard) mounted=1 ;; esac
done < "$MOUNTS"
[ "$mounted" = 1 ] || { echo 'ERROR SD card not mounted'; exit 1; }
[ -d "$SRC" ] && [ ! -L "$SRC" ] || { echo 'ERROR LUT source unavailable'; exit 1; }
candidate=0
for f in "$SRC"/*.bin; do
    [ -s "$f" ] && [ -f "$f" ] && [ ! -L "$f" ] || continue
    name=${f##*/}
    case "$name" in _*|.*|*[!a-zA-Z0-9_.-]*) continue ;; esac
    size=$("$BB" wc -c < "$f") || continue
    [ "$size" -eq 19712 ] 2>/dev/null || continue
    candidate=1; break
done
[ "$candidate" = 1 ] || { echo 'ERROR no size-checked standard LUT to import'; exit 1; }
[ -s "$D/filmlab/recipes.json" ] || [ -s "$DATA/filmlab/recipes.json" ] || { echo 'ERROR FilmLab seed unavailable'; exit 1; }
if [ "$action" = check ]; then echo 'READY for preparation'; exit 0; fi
NXWA_FILMLAB_ROOT="$D" sh "$D/filmlab-internal-init.sh" || { echo 'ERROR FilmLab preparation failed'; exit 1; }
NXWA_LUT_ROOT="$D" NXWA_LUT_SOURCE="$SRC" sh "$D/lut-internal-import.sh" || { echo 'ERROR LUT import incomplete; configuration unchanged'; exit 1; }
# Do not activate an empty or unusable library (existing files are never replaced).
usable=0
for f in "$DATA"/lut/looks/*.bin; do
    [ -s "$f" ] && [ -f "$f" ] && [ ! -L "$f" ] || continue
    name=${f##*/}
    case "$name" in _*|.*|*[!a-zA-Z0-9_.-]*) continue ;; esac
    size=$("$BB" wc -c < "$f") || continue
    [ "$size" -eq 19712 ] 2>/dev/null || continue
    usable=1; break
done
[ "$usable" = 1 ] || { echo 'ERROR no size-checked standard internal LUT; configuration unchanged'; exit 1; }
"$BB" sync || { echo 'ERROR asset sync failed; configuration unchanged'; exit 1; }
NXWA_STORAGE_ROOT="$D" sh "$D/storage-configctl.sh" set internal internal || {
    echo 'ERROR configuration update failed; inspect storage.conf before retrying'; exit 1;
}
echo 'OK internal resources prepared and selected'

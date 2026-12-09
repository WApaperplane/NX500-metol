#!/bin/sh
# Print the chosen FilmLab directory. This opt-in selector never imports SD data.
D=${NXWA_FILMLAB_ROOT:-/opt/usr/nx-ks}
DATA=${NXWA_DATA_ROOT:-/opt/usr/nxwa-data}
mounts=${FILMLAB_MOUNTS:-/proc/mounts}
[ -r "$mounts" ] || { echo 'ERROR mount table unavailable' >&2; exit 1; }
root_seen=0
while read -r device target rest; do
    case "$target" in
        /) root_seen=1 ;;
        /mnt/mmc|/opt/storage/sdcard) printf '%s\n' /mnt/mmc/filmlab; exit 0 ;;
    esac
done < "$mounts"
[ "$root_seen" = 1 ] || { echo 'ERROR incomplete mount table' >&2; exit 1; }
NXWA_FILMLAB_ROOT="$D" sh "$D/filmlab-internal-init.sh" >/dev/null || {
    echo 'ERROR internal library initialization failed' >&2; exit 1;
}
printf '%s\n' "$DATA/filmlab"

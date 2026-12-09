#!/bin/sh
# Explicit, additive import from the SD library. Existing internal files win.
D=${NXWA_LUT_ROOT:-/opt/usr/nx-ks}
SRC=${NXWA_LUT_SOURCE:-/mnt/mmc/looks}
DATA=${NXWA_DATA_ROOT:-/opt/usr/nxwa-data}
DEST=$DATA/lut/looks
BB=$D/busybox
[ -d "$SRC" ] && [ ! -L "$SRC" ] && [ -x "$BB" ] || { echo 'ERROR missing source or busybox'; exit 1; }
mkdir -p "$DEST" || { echo 'ERROR cannot create internal library'; exit 1; }
[ ! -L "$DEST" ] || { echo 'ERROR internal library is a symlink'; exit 1; }
added=0; kept=0; failed=0
hash_file() {
    _out=$("$BB" sha256sum "$1") || return 1
    _hash=${_out%% *}
    [ "${#_hash}" = 64 ] || return 1
    case "$_hash" in *[!0-9a-f]*) return 1 ;; esac
    printf '%s\n' "$_hash"
}
import_one() {
    _src=$1; _dest=$2
    [ -f "$_src" ] && [ ! -L "$_src" ] || return 0
    _name=${_src##*/}
    case "$_name" in _*|.*) return ;; *[!a-zA-Z0-9_.-]*) echo "SKIP unsupported name: $_name"; failed=$((failed+1)); return ;; esac
    if [ -e "$_dest" ] || [ -L "$_dest" ]; then kept=$((kept+1)); return; fi
    case "$_name" in
        *.bin)
            _size=$("$BB" wc -c < "$_src") || { failed=$((failed+1)); return; }
            [ "$_size" -eq 19712 ] 2>/dev/null || { echo "SKIP invalid LUT size: $_name"; failed=$((failed+1)); return; }
            ;;
    esac
    _before=$(hash_file "$_src") || { failed=$((failed+1)); return; }
    _tmp=$("$BB" mktemp "${_dest}.import.XXXXXX") || { failed=$((failed+1)); return; }
    if cp "$_src" "$_tmp" && [ -s "$_tmp" ] &&
       _copy=$(hash_file "$_tmp") && _after=$(hash_file "$_src") &&
       [ "$_before" = "$_copy" ] && [ "$_before" = "$_after" ]; then
        if ln "$_tmp" "$_dest" 2>/dev/null; then added=$((added+1))
        elif [ -e "$_dest" ] || [ -L "$_dest" ]; then kept=$((kept+1))
        else failed=$((failed+1)); fi
    else
        failed=$((failed+1))
    fi
    rm -f "$_tmp"
}
for f in "$SRC"/*.bin "$SRC"/*.cube; do
    import_one "$f" "$DEST/${f##*/}"
done
if [ -d "$SRC/_vlog" ] && [ ! -L "$SRC/_vlog" ]; then
    mkdir -p "$DEST/_vlog" || { echo 'ERROR cannot create V-Log library'; exit 1; }
    [ ! -L "$DEST/_vlog" ] || { echo 'ERROR V-Log library is a symlink'; exit 1; }
    for f in "$SRC/_vlog"/*.bin "$SRC/_vlog"/*.cube; do
        import_one "$f" "$DEST/_vlog/${f##*/}"
    done
fi
printf 'IMPORTED added=%s kept=%s failed=%s\n' "$added" "$kept" "$failed"
[ "$failed" = 0 ]

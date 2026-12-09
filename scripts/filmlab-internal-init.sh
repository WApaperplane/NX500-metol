#!/bin/sh
# Prepare an independent internal library on explicit invocation only.
# Never copy or overwrite a user's SD library.
D=${NXWA_FILMLAB_ROOT:-/opt/usr/nx-ks}
seed=$D/filmlab/recipes.json
DATA=${NXWA_DATA_ROOT:-/opt/usr/nxwa-data}
dir=$DATA/filmlab
dest=$dir/recipes.json
if [ -e "$dest" ] || [ -L "$dest" ]; then
    [ -s "$dest" ] && [ -f "$dest" ] && [ ! -L "$dest" ] || { echo 'ERROR invalid existing library'; exit 1; }
    echo 'ALREADY_EXISTS'
    exit 0
fi
[ -s "$seed" ] || { echo 'ERROR missing seed'; exit 1; }
mkdir -p "$dir" || { echo 'ERROR creating internal library'; exit 1; }
hash_file() {
    result=$("$D/busybox" sha256sum "$1") || return 1
    value=${result%% *}
    [ "${#value}" = 64 ] || return 1
    case "$value" in *[!0-9a-f]*) return 1 ;; esac
    printf '%s\n' "$value"
}
before=$(hash_file "$seed") || { echo 'ERROR hashing seed'; exit 1; }
tmp=$("$D/busybox" mktemp "$dir/.recipes.XXXXXX") || { echo 'ERROR creating seed staging file'; exit 1; }
trap 'rm -f "$tmp"' EXIT HUP INT TERM
cp "$seed" "$tmp" && [ -s "$tmp" ] || { echo 'ERROR copying seed'; exit 1; }
copied=$(hash_file "$tmp") && after=$(hash_file "$seed") || { echo 'ERROR verifying seed'; exit 1; }
[ "$before" = "$copied" ] && [ "$before" = "$after" ] || { echo 'ERROR seed changed or copy mismatch'; exit 1; }
# A hard link is exclusive: a concurrent initializer or existing user file wins.
if ln "$tmp" "$dest" 2>/dev/null; then
    echo 'INITIALIZED'
elif [ -f "$dest" ] && [ -s "$dest" ] && [ ! -L "$dest" ]; then
    echo 'ALREADY_EXISTS'
else
    echo 'ERROR publishing seed'
    exit 1
fi

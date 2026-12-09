#!/bin/sh
# Publish each file by same-filesystem rename, including running executables.
# Called by install.sh; never deletes files absent from the source tree.
set -eu
[ "$#" = 2 ] && [ -d "$1" ] || exit 2
compare_files() {
    if [ -x /mnt/mmc/scripts/busybox ]; then
        /mnt/mmc/scripts/busybox cmp -s "$1" "$2"
    else
        cmp -s "$1" "$2"
    fi
}
sync_tree() (
    source_dir=$1
    target_dir=$2
    mkdir -p "$target_dir" || exit 1
    for source in "$source_dir"/* "$source_dir"/.[!.]* "$source_dir"/..?*; do
        [ -e "$source" ] || [ -L "$source" ] || continue
        target=$target_dir/${source##*/}
        if [ -d "$source" ] && [ ! -L "$source" ]; then
            sync_tree "$source" "$target" || exit 1
            continue
        fi
        [ -f "$source" ] || [ -L "$source" ] || exit 1
        temp=$target.nx-sync.$$
        trap 'rm -f "$temp"' EXIT HUP INT TERM
        cp -a "$source" "$temp" || exit 1
        if [ -L "$source" ]; then
            [ "$(readlink "$source")" = "$(readlink "$temp")" ] || exit 1
        else
            compare_files "$source" "$temp" || exit 1
        fi
        mv -f "$temp" "$target" || exit 1
        trap - EXIT HUP INT TERM
    done
)
sync_tree "$1" "$2"

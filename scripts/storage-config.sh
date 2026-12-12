#!/bin/sh
# Source only. Parse a fixed data format; never execute configuration text.
_storage_config=$DATA/storage.conf
if [ -e "$_storage_config" ] || [ -L "$_storage_config" ]; then
    [ -f "$_storage_config" ] && [ ! -L "$_storage_config" ] && [ -r "$_storage_config" ] || {
        echo 'ERR invalid storage config' >&2; return 1;
    }
    _storage_lut=; _storage_film=
    _storage_cr=$(printf '\r')
    while IFS= read -r _storage_line || [ -n "$_storage_line" ]; do
        _storage_line=${_storage_line%"$_storage_cr"}
        case "$_storage_line" in
            ''|'#'*) continue ;;
            LUT_STORAGE=sd|LUT_STORAGE=internal)
                [ -z "$_storage_lut" ] || { echo 'ERR duplicate LUT_STORAGE' >&2; return 1; }
                _storage_lut=${_storage_line#*=} ;;
            FILMLAB_STORAGE=sd|FILMLAB_STORAGE=auto|FILMLAB_STORAGE=internal)
                [ -z "$_storage_film" ] || { echo 'ERR duplicate FILMLAB_STORAGE' >&2; return 1; }
                _storage_film=${_storage_line#*=} ;;
            *) echo 'ERR invalid storage config line' >&2; return 1 ;;
        esac
    done < "$_storage_config"
    [ -n "$_storage_lut" ] && [ -n "$_storage_film" ] || { echo 'ERR incomplete storage config' >&2; return 1; }
    [ -n "${LUT_STORAGE:-}" ] || LUT_STORAGE=$_storage_lut
    [ -n "${FILMLAB_STORAGE:-}" ] || FILMLAB_STORAGE=$_storage_film
    export LUT_STORAGE FILMLAB_STORAGE
fi

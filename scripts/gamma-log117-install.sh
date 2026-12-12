#!/bin/sh
# Install only the pinned Log117 closure. Does not activate gamma or rebuild fast start.
set -eu
DST=${GAMMA_DST:-/opt/usr/nx-ks/gamma}
VERSION=${GAMMA_VERSION_FILE:-/etc/version.info}
RUN=${GAMMA_RUN:-/tmp/nx-lut-lite}
fail() { printf 'RESULT=%s\n' "$1"; exit 1; }
# ---- 固件变体（2026-12-09）-------------------------------------------------
# Reframe 把 /usr/apps/.../di-camera-app 重编（.text 81 处 / 2499 字节原生菜单钩子），
# gamma 三件套第一跳硬校验原厂 app 指纹（fingerprint(app,4773516,0x24e04871)）会全部失败，
# V-Log 报 CAMERA_IDENTITY_UNAVAILABLE。两个变体的差异只在 3 个二进制 + 3 个脚本的 SHA 链，
# 其余逐字节相同；指纹常量换成 Reframe app 的 0xeae0725a。
detect_variant() {
    if [ -f /usr/lib/libnx500_native_features.so ] || [ -f /opt/usr/.nx500-pw-lut ]; then
        echo reframe
    else
        echo factory
    fi
}
VARIANT=${GAMMA_VARIANT:-$(detect_variant)}
case "$VARIANT" in
factory) DEF_SRC=/mnt/mmc/metol-extensions/log117
         ALT_SRC=/mnt/mmc/metol-extensions/log117-reframe
         PIN=a30ad550a68653d475aee8201e20dfbd16fd91802f2f5a41ea2e49c60fdcbf6f ;;
reframe) DEF_SRC=/mnt/mmc/metol-extensions/log117-reframe
         ALT_SRC=/mnt/mmc/metol-extensions/log117
         PIN=7dd371e9651def91fc6c7d7f88fee826b6d8fa70bd3f3878e9282db0888b4350 ;;
*) fail USAGE_BAD_VARIANT ;;
esac
SRC=${GAMMA_SRC:-$DEF_SRC}
hash() {
    if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1"
    else /opt/usr/nx-ks/busybox sha256sum "$1"; fi | cut -d' ' -f1
}
verify() {
    [ -d "$1" ] && [ ! -L "$1" ] && [ -f "$1/payload.sha256" ] && [ ! -L "$1/payload.sha256" ] || return 1
    [ "$(hash "$1/payload.sha256")" = "$PIN" ] || return 1
    while read -r expected name; do
        [ -f "$1/$name" ] && [ ! -L "$1/$name" ] || return 1
        # All names come from the pinned manifest; reject linked parents too.
        part=$name
        while [ "$part" != "${part%/*}" ]; do
            part=${part%/*}; [ ! -L "$1/$part" ] || return 1
        done
        [ "$(hash "$1/$name")" = "$expected" ] || return 1
    done < "$1/payload.sha256"
}
mode=${1:-install}
case "$mode" in check|install) ;; *) fail USAGE_INSTALL_OR_CHECK;; esac
if [ "$mode" = check ]; then
    verify "$DST" || fail VERIFY_FAILED
    printf 'RESULT=PAYLOAD_VERIFIED\nACTIVATED=false\n'; exit 0
fi
if [ -z "${GAMMA_SRC:-}" ]; then
    if [ ! -d "$SRC" ] && [ -d "$ALT_SRC" ]; then
        fail VARIANT_MISMATCH
    fi
else
    case "$SRC" in
    *log117-reframe*) [ "$VARIANT" = reframe ] || fail VARIANT_MISMATCH ;;
    esac
fi
grep -q '^NX500$' "$VERSION" && grep -q '^1.12$' "$VERSION" || fail UNSUPPORTED_FIRMWARE
verify "$SRC" || fail SOURCE_VERIFY_FAILED
[ ! -e "$RUN/clean-log.policy" ] && [ ! -e "$RUN/session/ready" ] && [ ! -e "$RUN/clean-log-command.lock" ] || fail ACTIVE_GAMMA_SESSION
if verify "$DST"; then
    printf 'RESULT=ALREADY_INSTALLED\nACTIVATED=false\n'; exit 0
fi
parent=${DST%/*}
[ -d "$parent" ] && [ ! -L "$parent" ] && [ ! -L "$DST" ] || fail TARGET_UNAVAILABLE
lock=$parent/.gamma-install.lock
mkdir "$lock" 2>/dev/null || fail INSTALL_BUSY
stage=$parent/.gamma-log117-new-$$
backup=$parent/gamma-before-log117-$(date +%Y%m%d%H%M%S)-$$
trap 'rm -rf "$stage" 2>/dev/null || :; rmdir "$lock" 2>/dev/null || :' 0
mkdir "$stage" || fail STAGING_FAILED
while read -r expected name; do
    mkdir -p "$stage/$(dirname "$name")" || fail MKDIR_FAILED
    cp "$SRC/$name" "$stage/$name" || fail COPY_FAILED
    case "$name" in *.sh|bin/*|compat/*) chmod 755 "$stage/$name";; *) chmod 644 "$stage/$name";; esac
done < "$SRC/payload.sha256"
cp "$SRC/payload.sha256" "$stage/payload.sha256"
verify "$stage" || fail STAGED_VERIFY_FAILED
# Preserve runtime-owned state when replacing an installed RC5 tree.
if [ -e "$DST/state" ]; then
    [ -d "$DST/state" ] && [ ! -L "$DST/state" ] || fail STATE_CONFLICT
    cp -a "$DST/state" "$stage/state" || fail STATE_COPY_FAILED
fi
if [ -e "$DST" ]; then mv "$DST" "$backup" || fail BACKUP_RENAME_FAILED; fi
if ! mv "$stage" "$DST"; then
    [ ! -e "$backup" ] || mv "$backup" "$DST"
    fail PUBLISH_FAILED
fi
# 只保留最近 2 份历史备份，避免多次升级把 p14 内部闪存写满
_keep=0
for _old in $(ls -1dr "$parent"/gamma-before-log117-* 2>/dev/null); do
    [ -d "$_old" ] || continue
    _keep=$((_keep + 1))
    [ "$_keep" -le 2 ] || rm -rf "$_old" 2>/dev/null || :
done
sync
printf 'RESULT=INSTALLED\nPROFILE=log117\nVARIANT=%s\nACTIVATED=false\nBACKUP=%s\n' "$VARIANT" "$backup"

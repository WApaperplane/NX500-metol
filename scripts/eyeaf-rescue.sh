#!/bin/sh
# eyeaf-rescue.sh — 不依赖 di-camera-app、不依赖网络、不依赖 systemd 运行态
#
# 用途：unit 被改坏 / App 黑屏时，把 di-camera-app.service 恢复为不含 launch.sh
# 的版本，并清掉 $STATE/enabled。可经 SD 卡 install.sh（dfmsd 触发）或 SSH 执行。
#
# 候选来源，按优先级：
#   1. $UNIT.eyeaf.bak          —— 改 unit 前留在同分区的副本（最原始）
#   2. $STATE/unit.bak          —— p14 上的备份
#   3. NX_EYEAF_UNIT_SOURCE     —— 手工指定的原厂 unit（例如从发布包解出来的）
#
# 用法：eyeaf-rescue.sh status | restore
set -u
STATE=${NX_EYEAF_STATE:-/opt/usr/nx-ks/eyeaf}
UNIT=${NX_EYEAF_UNIT:-/usr/lib/systemd/system/di-camera-app.service}
BB=${NX_EYEAF_BUSYBOX:-/opt/usr/nx-ks/busybox}
die() { printf 'EYEAF_RESCUE reason=%s\n' "$1"; exit "${2:-1}"; }

sha() {
    if [ -x "$BB" ]; then "$BB" sha256sum "$1" 2>/dev/null | awk '{print $1}'
    else sha256sum "$1" 2>/dev/null | awk '{print $1}'; fi
}

# 候选必须自身可解析：一行 ExecStart，且不能是 launch.sh（否则恢复等于没恢复）
candidate_ok() {
    [ -f "$1" ] && [ ! -L "$1" ] || return 1
    grep -q '^ExecStart=' "$1" || return 1
    grep -q 'launch\.sh' "$1" && return 1
    [ "$(grep -c '^ExecStart=' "$1" 2>/dev/null | head -1)" = 1 ] || return 1
    return 0
}

pick() {
    for c in "$UNIT.eyeaf.bak" "$STATE/unit.bak" "${NX_EYEAF_UNIT_SOURCE:-}"; do
        [ -n "$c" ] || continue
        candidate_ok "$c" && { printf '%s\n' "$c"; return 0; }
    done
    return 1
}

case "${1:-status}" in
status)
    echo "UNIT $UNIT"
    echo "CURRENT $(grep '^ExecStart=' "$UNIT" 2>/dev/null | head -1)"
    src=$(pick) || src=
    echo "CANDIDATE ${src:-none}"
    [ -f "$STATE/enabled" ] && echo "ENABLED yes" || echo "ENABLED no"
    ;;
restore)
    src=$(pick) || die NO_VALID_CANDIDATE
    if [ "${NX_EYEAF_NO_REMOUNT:-0}" != 1 ]; then
        mount -o remount,rw / 2>/dev/null || die REMOUNT_FAILED
    fi
    tmp="$UNIT.rescue.new"
    cp "$src" "$tmp" || die COPY_FAILED
    [ "$(sha "$tmp")" = "$(sha "$src")" ] || { rm -f "$tmp"; die COPY_SHORT; }
    # 覆盖写而不是 rm+mv：恢复的目标是"文件一定回来"，断电时旧文件仍在。
    cp "$tmp" "$UNIT" || { rm -f "$tmp"; die WRITE_FAILED; }
    rm -f "$tmp"
    if [ "${NX_EYEAF_NO_REMOUNT:-0}" != 1 ]; then
        sync; mount -o remount,ro / 2>/dev/null || :
    fi
    candidate_ok "$UNIT" || die RESTORE_UNVERIFIED
    rm -f "$STATE/enabled" 2>/dev/null
    if [ "${NX_EYEAF_NO_RELOAD:-0}" != 1 ] && command -v systemctl >/dev/null 2>&1; then
        systemctl daemon-reload 2>/dev/null || :
    fi
    echo "EYEAF_RESCUE_OK from=$src"
    ;;
*)
    printf 'EYEAF_RESCUE reason=INVALID_COMMAND\n'; exit 2 ;;
esac

#!/bin/sh
# Metol eyeaf 救援包 —— 插卡只做一件事：把 di-camera-app.service 恢复成
# 不含 launch.sh 的版本，并清掉 $STATE/enabled。
#
# 触发方式：SD 根放 info.tg + nx_cs.adj + 本文件（dfmsd 会执行 /mnt/mmc/install.sh，
# 不依赖 di-camera-app）。这张卡不能和主安装包同时用——两者都叫 install.sh。
#
# 不依赖 busybox / 网络 / systemd 运行态；只用 rootfs 自带的 cp/grep/mv/mount。
set -u
STATE=${NX_EYEAF_STATE:-/opt/usr/nx-ks/eyeaf}
UNIT=${NX_EYEAF_UNIT:-/usr/lib/systemd/system/di-camera-app.service}
POPUP=${NX_EYEAF_POPUP:-/opt/usr/nx-ks/popup_timeout}

say() {
    printf 'EYEAF_RESCUE %s\n' "$*"
    [ -x "$POPUP" ] && "$POPUP" " [ $* ] " 3
}

candidate_ok() {
    [ -f "$1" ] && [ ! -L "$1" ] || return 1
    grep -q '^ExecStart=' "$1" || return 1
    grep -q 'launch\.sh' "$1" && return 1
    [ "$(grep -c '^ExecStart=' "$1" 2>/dev/null)" = 1 ] || return 1
    return 0
}

pick() {
    for c in "$UNIT.eyeaf.bak" "$STATE/unit.bak" "${NX_EYEAF_UNIT_SOURCE:-}"; do
        [ -n "$c" ] || continue
        candidate_ok "$c" && { printf '%s\n' "$c"; return 0; }
    done
    return 1
}

src=$(pick) || { say "NO_VALID_CANDIDATE 无可用备份，未改动任何文件"; exit 1; }

if [ "${NX_EYEAF_NO_REMOUNT:-0}" != 1 ]; then
    mount -o remount,rw / 2>/dev/null || { say "REMOUNT_FAILED"; exit 1; }
fi

tmp="$UNIT.rescue.new"
cp "$src" "$tmp" || { rm -f "$tmp"; say "COPY_FAILED"; exit 1; }
# 覆盖写而不是 rm+mv：恢复的目标是"文件一定回来"，断电时旧文件仍在。
cp "$tmp" "$UNIT" || { rm -f "$tmp"; say "WRITE_FAILED"; exit 1; }
rm -f "$tmp"

if [ "${NX_EYEAF_NO_REMOUNT:-0}" != 1 ]; then
    sync
    mount -o remount,ro / 2>/dev/null || :
fi

candidate_ok "$UNIT" || { say "RESTORE_UNVERIFIED"; exit 1; }
rm -f "$STATE/enabled" 2>/dev/null

if command -v systemctl >/dev/null 2>&1; then
    systemctl daemon-reload 2>/dev/null || :
fi

say "OK 已恢复 unit（from $src），开关已清；正常关机再开机即可回到原厂行为"
exit 0

#!/bin/sh
# nxwifi-rvf.sh — RVF 0.4.1（图传 / 网页遥控）会话入口
#
# 状态：**未接入 NXUI，未上机**。这是接入层的可测骨架。
#
# 上游约束（metol-extensions/rvf041/README.md）：
#   · 二进制把安装路径编译期固定在 /opt/usr/nx-lut-lite，不能与旧版并存
#   · `wifi.sh rvf <window>` 需要原厂窗口 ID；窗口所有权由调用方（NXUI）管理
#   · 状态块含 Wi-Fi 凭据（password_hex / ssid_hex）⇒ 本层只输出白名单键，
#     并且**不写日志文件**
#
# 用法：
#   nxwifi-rvf.sh avail            载荷是否齐（不执行相机程序）
#   nxwifi-rvf.sh status           状态（脱敏）
#   nxwifi-rvf.sh start <window>   起会话（窗口 ID 必须是十进制数字）
#   nxwifi-rvf.sh stop             停会话并回读确认
#
# 退出码：0 成功 / 1 失败或载荷缺失 / 2 已有命令在跑 / 3 与旧热点冲突
set -u
# 0.4.1 的 nxl-wifi-radio 把安装路径编译期钉在 /opt/usr/nx-lut-lite，
# 启动的进程必须来自那里（身份校验比对 /proc/pid/exe）。所以默认跑替换
# 安装器落地的那个 wifi.sh，而不是仓库/同步目录里的载荷副本。
D=${NX_RVF_ROOT:-/opt/usr/nx-lut-lite}
W=$D/wifi.sh
BB=${NX_RVF_BUSYBOX:-/opt/usr/nx-ks/busybox}
LOCK=${NX_RVF_LOCK:-/tmp/nx-lut-lite/rvf-cmd.lock}
HOT_OWNER=${NX_RVF_HOT_OWNER:-/tmp/nx-lut-lite/wifi-hotspot.owner}

die() { printf 'RVF_ERROR reason=%s\n' "$1"; exit "${2:-1}"; }

# 白名单：只放行无凭据的状态键。未知键一律丢弃（新增键要显式加进来）。
scrub() {
    while IFS= read -r line; do
        case "$line" in
            running=*|connected=*|ap_state=*|ap_valid=*|ip=*|url=*|mode=*|owned=*|\
            security=*|reason=*|end=*|stage=*|phase=*|exit=*|charset=*|tap=*)
                printf '%s\n' "$line" ;;
        esac
    done
}

lock_acquire() {
    mkdir -p "${LOCK%/*}" 2>/dev/null
    exec 9>>"$LOCK" || die RVF_LOCK_UNAVAILABLE 1
    if [ -x "$BB" ]; then
        "$BB" flock -n 9 2>/dev/null; return $?
    fi
    if command -v flock >/dev/null 2>&1; then
        flock -n 9; return $?
    fi
    return 0   # 无 flock 时降级为不加锁；调用方仍应串行
}

owner_alive() {
    [ -f "$HOT_OWNER" ] || return 1
    # 真实文件首行是「PID 启动tick 阶段」，不是纯数字。把整行当数字会把
    # 活着的 owner 判成"没有 owner"，于是与旧热点并行起两个会话。
    o=
    { IFS=' ' read -r o _ignored || :; } <"$HOT_OWNER" 2>/dev/null
    case "${o:-}" in ''|*[!0-9]*) return 1 ;; esac
    kill -0 "$o" 2>/dev/null
}

case "${1:-status}" in
avail)
    [ -f "$W" ] && [ -x "$W" ] || die RVF_PAYLOAD_MISSING 1
    [ -x "$D/bin/nxl-wifi-server" ] || die RVF_SERVER_MISSING 1
    [ -d "$D/wireless/web" ] || die RVF_WEB_MISSING 1
    echo RVF_PAYLOAD_OK
    ;;
status)
    lock_acquire || die RVF_BUSY 2
    [ -f "$W" ] || die RVF_PAYLOAD_MISSING 1
    out=$(sh "$W" rvf-status 2>&1 9>&-) || { printf '%s\n' "$out" | scrub; die RVF_STATUS_FAILED 1; }
    printf '%s\n' "$out" | scrub
    ;;
start)
    win=${2:-}
    case "$win" in ''|*[!0-9]*) die RVF_WINDOW_UNAVAILABLE 1 ;; esac
    lock_acquire || die RVF_BUSY 2
    [ -f "$W" ] || die RVF_PAYLOAD_MISSING 1
    if owner_alive; then die RVF_CONFLICT_HOTSPOT_OWNER 3; fi
    out=$(sh "$W" rvf "$win" 2>&1 9>&-) || { printf '%s\n' "$out" | scrub; die RVF_START_FAILED 1; }
    printf '%s\n' "$out" | scrub
    ;;
stop)
    lock_acquire || die RVF_BUSY 2
    [ -f "$W" ] || die RVF_PAYLOAD_MISSING 1
    out=$(sh "$W" rvf-stop 2>&1 9>&-) || { printf '%s\n' "$out" | scrub; die RVF_STOP_FAILED 1; }
    printf '%s\n' "$out" | scrub
    # 回读确认。0.4.1 在会话未就绪/已退出时给的是 ap_valid=0 与 ap_state=-1；
    # 只认 ap_state=0 会让正常停止被判"未确认"。三个"已停"形态都接受。
    final=$(sh "$W" rvf-status 2>&1 9>&-) || true
    printf '%s\n' "$final" | scrub
    if printf '%s\n' "$final" | grep -q '^running=0$'; then exit 0; fi
    if printf '%s\n' "$final" | grep -q '^ap_state=0$'; then exit 0; fi
    if printf '%s\n' "$final" | grep -q '^ap_state=-1$'; then exit 0; fi
    die RVF_STOP_UNCONFIRMED 1
    ;;
*)
    printf 'RVF_ERROR reason=RVF_INVALID_COMMAND\n'
    exit 1
    ;;
esac

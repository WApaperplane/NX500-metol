#!/bin/sh
# ssh_hint.sh — 远程登录提示（菜单「IP: x.x.x.x [SSH开]」那一行）
#
# 背景（2026-11-10 实测复盘）：
#   telnetd 二进制从来没进过 release 包 —— .gitignore 里一条裸 `telnetd` 规则
#   把 scripts/telnetd 挡在 git 之外，本地树里也没有它，于是每次打包都少这一个
#   文件。结果新装机上「Telnet 开/关」那一行只会去拉一个不存在的 $D/telnetd。
#   telnet/FTP 自 2026-11-02 起已退役，远程通路改为 dropbear ssh（22 端口）。
#   本脚本就是那条通知：菜单上显示状态，按下给连接串，顺便补齐 ssh 的启动。
#
# 判据用 /proc/net/tcp 的监听项（:0016 = 22），不用 pidof —— 相机 busybox 的
# pidof 行为在 2026-11-08 已经坑过一次，端口比进程名可靠。
#
# 用法：
#   ssh_hint.sh            打印状态与连接串
#   ssh_hint.sh --status   只打印「SSH开」/「SSH关」（gen_menu.sh 用）
#   ssh_hint.sh --ui       相机屏上弹窗（菜单按钮调用；没起就顺手拉起）
#   ssh_hint.sh --start    仅在没监听时拉起 dropbear，不弹窗
set -u

D=/opt/usr/nx-ks
BB=$D/busybox
DB=$D/dropbear
MODE=${1:-show}
# 语言：包内 scripts/nxui/lang 一行（zh / en）。EN 包把它覆盖成 en，
# 这样"生成出来的"文案（SSH 状态、弹窗）也跟着走，不用维护第二份脚本。
NX_LANG=$($BB head -1 "$D/nxui/lang" 2>/dev/null | $BB tr -d ' \r\n')
[ -n "${NX_LANG:-}" ] || NX_LANG=zh

ip_addr() {
    $BB ip addr ls 2>/dev/null | $BB awk '
        /inet / && /(mlan0|uap0|lan0)/ {
            for (i = 1; i <= NF; i++)
                if ($i ~ /^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+\//) {
                    ip = $i; sub(/\/.*/, "", ip)
                    if ($0 ~ /mlan0/) { m = ip }
                    else if ($0 ~ /uap0/ && u == "") { u = ip }
                    else if (l == "") { l = ip }
                    break
                }
        }
        END {
            if (m != "") print m
            else if (u != "") print u
            else if (l != "") print l
        }'
}

listening() {
    [ -r /proc/net/tcp ] || return 1
    $BB awk '$4 == "0A" && $2 ~ /:0016$/ { found = 1 } END { exit !found }' /proc/net/tcp
}

start_ssh() {
    listening && return 0
    [ -f "$DB/dropbear" ] || return 1
    # SD 卡 FAT 挂载会丢可执行位，cp -ar 之后是 0644 ⇒ 必须先补位再判 -x
    chmod +x "$DB/dropbear" "$DB/dropbearkey" "$DB/sftp-server" "$DB/run.sh" 2>/dev/null
    [ -x "$DB/dropbear" ] || return 1
    [ -f "$DB/dropbear_ed25519_host_key" ] || \
        "$DB/dropbearkey" -t ed25519 -f "$DB/dropbear_ed25519_host_key" >/dev/null 2>&1
    if [ -f "$DB/authorized_keys" ]; then
        mkdir -p /root/.ssh 2>/dev/null
        cp -f "$DB/authorized_keys" /root/.ssh/authorized_keys 2>/dev/null
        chmod 700 /root/.ssh 2>/dev/null
        chmod 600 /root/.ssh/authorized_keys 2>/dev/null
    fi
    DB_AUTH="-B"
    if [ -f "$DB/pubkey_only" ] && [ -s "$DB/authorized_keys" ]; then
        DB_AUTH="-s -g"
    fi
    # shellcheck disable=SC2086
    $BB setsid "$DB/run.sh" -F $DB_AUTH -p 22 \
        -r "$DB/dropbear_ed25519_host_key" >>/tmp/db.log 2>&1 </dev/null &
    i=0
    while [ "$i" -lt 20 ]; do
        listening && return 0
        i=$((i + 1))
        $BB sleep 0.1
    done
    listening
}

state() {
    if [ "$NX_LANG" = en ]; then
        if listening; then echo "SSH on"; else echo "SSH off"; fi
    else
        if listening; then echo "SSH开"; else echo "SSH关"; fi
    fi
}

case "$MODE" in
    --status)
        state
        exit 0
        ;;
    --start)
        start_ssh && { echo "OK ssh listening on 22"; exit 0; }
        echo "ERR ssh not listening; see /tmp/db.log"
        exit 1
        ;;
    --ui|show) ;;
    *)
        echo "usage: ssh_hint.sh [--status|--ui|--start]"
        exit 2
        ;;
esac

[ "$MODE" = --ui ] && start_ssh

IP=$(ip_addr)
[ -n "${IP:-}" ] || { [ "$NX_LANG" = en ] && IP="WiFi off" || IP="WiFi未开"; }
ST=$(state)

if [ "$MODE" = --ui ]; then
    if listening; then
        [ "$NX_LANG" = en ] && MSG="ssh root@$IP  (blank password)" || MSG="ssh root@$IP  空密码"
    else
        [ "$NX_LANG" = en ] && MSG="ssh not running · see /tmp/db.log" || MSG="ssh 未启动 · 看 /tmp/db.log"
    fi
    if [ -x "$D/nxdialog.sh" ]; then
        if listening; then
            if [ "$NX_LANG" = en ]; then
                "$D/nxdialog.sh" "SSH · $ST" "IP: $IP" "ssh root@$IP" "Port 22 · key or blank pass"
            else
                "$D/nxdialog.sh" "SSH · $ST" "IP: $IP" "ssh root@$IP" "端口 22 · 公钥或空密码"
            fi
        else
            "$D/nxdialog.sh" "SSH · $ST" "IP: $IP" "$MSG"
        fi
    elif [ -x "$D/popup_timeout" ]; then
        "$D/popup_timeout" "$MSG" 5 >/dev/null 2>&1 &
    fi
    echo "SSH $ST ip=$IP"
    exit 0
fi

echo "state : $ST"
echo "ip    : $IP"
if [ "$NX_LANG" = en ]; then
    echo "login : ssh root@$IP   (port 22, blank password; or add your public key to $DB/authorized_keys)"
    listening || echo "hint  : sh $D/ssh_hint.sh --start    # or read /tmp/db.log"
else
    echo "login : ssh root@$IP   (端口 22，空密码；或把自己的公钥写进 $DB/authorized_keys)"
    listening || echo "hint  : sh $D/ssh_hint.sh --start    # 或看 /tmp/db.log"
fi

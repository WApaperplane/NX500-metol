#!/bin/sh
# eyeaf-install.sh — Portrait6 眼库的 F1 形态安装器（无快照 / 无 rescue）
#
# 与原 EYE28 交付包的区别：
#   · 不写 `armed`，不依赖 boot_id/快照；开关是 $STATE/enabled
#   · 不调 claim.arm（它以 O_EXCL 只能成功一次），回执由 launch.sh 追加 launch.log
#   · payload 落 p14（/opt/usr/nx-ks/eyeaf），刷机不丢；只有 unit 的 ExecStart 一行会丢
#
# 用法：
#   eyeaf-install.sh check              只读预检
#   eyeaf-install.sh install            布置 payload + 改 unit → launch.sh + enable
#   eyeaf-install.sh enable | disable   开关（下次启动生效）
#   eyeaf-install.sh status
#   eyeaf-install.sh rollback           还原 unit、删状态目录
#
# 未上机。所有写入步骤先在临时件上完成再替换；失败即停并保留可回滚线索。
set -u
D=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
PAYLOAD=${NX_EYEAF_PAYLOAD:-/opt/usr/nx-ks/metol-extensions/portrait6/deploy}
STATE=${NX_EYEAF_STATE:-/opt/usr/nx-ks/eyeaf}
UNIT=${NX_EYEAF_UNIT:-/usr/lib/systemd/system/di-camera-app.service}
APP=${NX_EYEAF_APP:-/usr/apps/com.samsung.di-camera-app/bin/di-camera-app}
BB=${NX_EYEAF_BUSYBOX:-/opt/usr/nx-ks/busybox}
APP_PINS=${NX_EYEAF_APP_PINS:-'55dcc78143724435a2e38b9e0d809960bd728668634bbcf7532ce137f882eb04  ec3951233eb81af69f4461cc2e8c44d247ec03f4467305cd8200b11f7f61bca4'}

die() { printf 'EYEAF_ERROR reason=%s\n' "$1"; exit "${2:-1}"; }

sha() {
    if [ -x "$BB" ]; then "$BB" sha256sum "$1" 2>/dev/null | awk '{print $1}'
    else sha256sum "$1" 2>/dev/null | awk '{print $1}'; fi
}

app_ok() {
    id=$(sha "$APP") || return 1
    for p in $APP_PINS; do [ "$id" = "$p" ] && return 0; done
    return 1
}

# 黑屏后的救援通道：unit 写坏 ⇒ App 不起 ⇒ 原生菜单（含蓝牙开关）不可用
# ⇒ init.sh（靠蓝牙钩子）不会跑 ⇒ SSH 也不在。所以安装前先确认 SSH 已经活着。
ssh_alive() {
    if [ -x "$BB" ]; then
        "$BB" pidof dropbear >/dev/null 2>&1 && return 0
    fi
    command -v pidof >/dev/null 2>&1 && pidof dropbear >/dev/null 2>&1 && return 0
    command -v pgrep >/dev/null 2>&1 && pgrep -x dropbear >/dev/null 2>&1 && return 0
    return 1
}

payload_ok() {
    [ -d "$PAYLOAD" ] && [ ! -L "$PAYLOAD" ] || return 1
    for f in nxl-eye-af.so launch.sh verify-payload.sh manifest.json; do
        [ -f "$PAYLOAD/$f" ] && [ ! -L "$PAYLOAD/$f" ] || return 1
    done
    sh "$PAYLOAD/verify-payload.sh" "$PAYLOAD" || return 1
}

unit_exec() {
    grep '^ExecStart=' "$UNIT" 2>/dev/null | head -1
}

# rootfs 的 rw 窗口必须无条件关闭：任何一条失败路径漏掉 remount,ro，
# 都会把整棵树留在可写状态（掉电时文件系统不一致）。
rw_on() {
    [ "${NX_EYEAF_NO_REMOUNT:-0}" = 1 ] && return 0
    mount -o remount,rw / 2>/dev/null
}
rw_off() {
    [ "${NX_EYEAF_NO_REMOUNT:-0}" = 1 ] && return 0
    sync 2>/dev/null
    mount -o remount,ro / 2>/dev/null || :
    return 0
}

# rm+mv 之间若 mv 失败，unit 会暂时不存在；用同分区副本立刻补回来。
unit_reinstate() {
    [ -f "$UNIT" ] && return 0
    [ -f "$UNIT.eyeaf.bak" ] || return 1
    cp "$UNIT.eyeaf.bak" "$UNIT" 2>/dev/null || return 1
    sync
    return 0
}

# 把 unit 的 ExecStart 换成 $STATE/launch.sh，保留原参数。返回 0 表示已就位。
unit_point_to_launcher() {
    line=$(unit_exec) || return 1
    [ -n "$line" ] || return 1
    # 幂等：已经是本安装器的启动器（带不带参数都算）就直接成功。
    # 必须放在解析 bin 之前：此时第一个词是 /bin/sh，不是 App 路径。
    case "$line" in
        "ExecStart=/bin/sh $STATE/launch.sh"|"ExecStart=/bin/sh $STATE/launch.sh "*) return 0 ;;
    esac
    rest=${line#ExecStart=}
    bin=${rest%% *}
    args=
    [ "$rest" != "$bin" ] && args=${rest#"$bin"}
    # launch.sh 里 exec 的是硬编码路径；unit 指向别处时换掉 ExecStart 会让
    # 实际启动的目标漂移（例如指向 c2 补丁体或包装脚本）。只接受同一个二进制，
    # 且不接受任何参数之外的包装形态。
    [ "$bin" = "/usr/apps/com.samsung.di-camera-app/bin/di-camera-app" ] || return 1
    want="ExecStart=/bin/sh $STATE/launch.sh$args"
    mkdir -p "$STATE" || return 1
    [ -f "$STATE/unit.bak" ] || cp "$UNIT" "$STATE/unit.bak" || return 1
    [ "$(sha "$STATE/unit.bak")" = "$(sha "$UNIT")" ] || return 1
    # ★ 顺序：rootfs 是只读的，往 unit 同目录写任何东西都必须先 remount。
    # 早期版本把 .eyeaf.bak 写在 rw_on 之前，真实机上会在这里就失败——
    # 测试用 NO_REMOUNT 掩盖了它。现在 rw 先开，再写同分区副本。
    rw_on || return 1
    # 同分区副本只在首次创建：rm+mv 之间有"unit 不存在"的窗口期，断电靠它就地找回。
    # 复用已有副本，避免第二次安装把"已被改过的 unit"当成原厂备份。
    if [ ! -f "$UNIT.eyeaf.bak" ]; then
        cp "$UNIT" "$UNIT.eyeaf.bak" || { rw_off; return 1; }
    fi
    tmp="$UNIT.eyeaf.new"
    awk -v want="$want" '
        /^ExecStart=/ { if (!done) { print want; done=1; next } }
        { print }
    ' "$UNIT" >"$tmp" || { rm -f "$tmp"; rw_off; return 1; }
    n=$(grep -c "launch.sh" "$tmp" 2>/dev/null | head -1)
    case "$n" in ''|*[!0-9]*) rm -f "$tmp"; rw_off; return 1 ;; esac
    [ "$n" -ge 1 ] || { rm -f "$tmp"; rw_off; return 1; }
    # 新文件必须仍是一条可解析的 unit：有 [Service] 段且 ExecStart 只有一行
    grep -q '^\[Service\]' "$tmp" || { rm -f "$tmp"; rw_off; return 1; }
    [ "$(grep -c '^ExecStart=' "$tmp" 2>/dev/null | head -1)" = 1 ] || { rm -f "$tmp"; rw_off; return 1; }
    sync
    if ! rm -f "$UNIT"; then
        rm -f "$tmp"; rw_off; return 1
    fi
    if ! mv "$tmp" "$UNIT"; then
        rm -f "$tmp"
        unit_reinstate || :
        rw_off
        return 1
    fi
    rw_off
    # ★ 顺序：daemon-reload 必须在 systemctl show 之前。PID 1 不会因为磁盘变了
    # 就自己重读 unit；先查后 reload 的话，正常安装必然被判失败并回滚。
    reload
    if ! unit_verify; then
        unit_restore
        return 1
    fi
    return 0
}

# 读回校验：磁盘内容 + systemd 是否真的解析到新行（只读，安全）。
unit_verify() {
    grep -Fq "ExecStart=/bin/sh $STATE/launch.sh" "$UNIT" 2>/dev/null || return 1
    if [ "${NX_EYEAF_NO_RELOAD:-0}" != 1 ] && command -v systemctl >/dev/null 2>&1; then
        systemctl show di-camera-app.service -p ExecStart --no-pager 2>/dev/null \
            | grep -q "launch.sh" || return 1
    fi
    return 0
}

unit_restore() {
    src=
    [ -f "$UNIT.eyeaf.bak" ] && src="$UNIT.eyeaf.bak"
    [ -n "$src" ] || { [ -f "$STATE/unit.bak" ] && src="$STATE/unit.bak"; }
    [ -n "$src" ] || return 1
    rw_on || return 1
    tmp="$UNIT.eyeaf.restore.new"
    cp "$src" "$tmp" || { rw_off; return 1; }
    [ "$(sha "$tmp")" = "$(sha "$src")" ] || { rm -f "$tmp"; rw_off; return 1; }
    grep -q '^ExecStart=' "$tmp" || { rm -f "$tmp"; rw_off; return 1; }
    if grep -q 'launch\.sh' "$tmp"; then
        rm -f "$tmp"; rw_off; return 1
    fi
    # 恢复目标是"文件必须回来"，所以用覆盖写而不是 rm+mv：断电时旧文件仍在。
    cp "$tmp" "$UNIT" || { rm -f "$tmp"; rw_off; return 1; }
    rm -f "$tmp"
    rw_off
    grep -q '^ExecStart=' "$UNIT" || return 1
    return 0
}

reload() {
    [ "${NX_EYEAF_NO_RELOAD:-0}" = 1 ] && return 0
    command -v systemctl >/dev/null 2>&1 || return 0
    systemctl daemon-reload 2>/dev/null || :
}

case "${1:-status}" in
check)
    payload_ok && echo "PAYLOAD ok ($PAYLOAD)" || die PAYLOAD_INVALID
    app_ok && echo "APP pin ok" || die APP_NOT_PINNED
    [ -f "$UNIT" ] || die UNIT_MISSING
    echo "UNIT $(unit_exec)"
    [ -f "$STATE/enabled" ] && echo "STATE enabled" || echo "STATE disabled"
    ;;
install)
    payload_ok || die PAYLOAD_INVALID
    app_ok || die APP_NOT_PINNED
    [ -f "$UNIT" ] || die UNIT_MISSING
    if ! ssh_alive; then
        [ "${NX_EYEAF_ALLOW_NO_SSH:-0}" = 1 ] || die NO_REMOTE_RESCUE_PATH
    fi
    mkdir -p "$STATE" || die STATE_UNWRITABLE
    tmp="$STATE/.payload.$$"
    rm -rf "$tmp"
    mkdir -p "$tmp" || die STATE_UNWRITABLE
    for f in "$PAYLOAD"/*; do
        [ -f "$f" ] || continue
        # 旧包的休眠链组件即使被误放进 payload 也不落 state：
        # nx-on-wake / nx-eye-resume.service / claim.arm 是 10-16 软砖那条链的入口，
        # F1 不需要它们，留着只会给下次误 enable 留机会。
        case "${f##*/}" in
            wake.sh|nx-eye-resume.service|claim.arm|resume.sh) continue ;;
        esac
        cp "$f" "$tmp/" || { rm -rf "$tmp"; die COPY_FAILED; }
        [ "$(sha "$f")" = "$(sha "$tmp/$(basename "$f")")" ] || { rm -rf "$tmp"; die COPY_SHORT; }
    done
    chmod 755 "$tmp/launch.sh" "$tmp/verify-payload.sh" 2>/dev/null
    chmod 644 "$tmp"/*.so 2>/dev/null
    for f in "$tmp"/*; do
        b=$(basename "$f")
        rm -f "$STATE/$b"
        mv "$f" "$STATE/$b" || { rm -rf "$tmp"; die PUBLISH_FAILED; }
    done
    rmdir "$tmp" 2>/dev/null
    sh "$STATE/verify-payload.sh" "$STATE" || die STATE_VERIFY_FAILED
    # 改 unit 之前确认启动器本身能被 shell 解析：unit 一旦指向一个语法坏的脚本，
    # 冷启动时 App 就起不来（黑屏）。这一步比哈希更直接。
    if ! sh -n "$STATE/launch.sh" 2>/dev/null; then die LAUNCHER_SYNTAX; fi
    unit_point_to_launcher || die UNIT_PATCH_FAILED
    printf 'installed %s\n' "$(date '+%Y-%m-%d %H:%M:%S' 2>/dev/null)" >"$STATE/enabled" || die ENABLE_FAILED
    reload
    echo "EYEAF_INSTALL_OK state=$STATE"
    ;;
enable)
    [ -d "$STATE" ] || die STATE_MISSING
    sh "$STATE/verify-payload.sh" "$STATE" || die STATE_VERIFY_FAILED
    printf 'enabled %s\n' "$(date '+%Y-%m-%d %H:%M:%S' 2>/dev/null)" >"$STATE/enabled" || die ENABLE_FAILED
    echo EYEAF_ENABLED
    ;;
disable)
    rm -f "$STATE/enabled" || die DISABLE_FAILED
    echo EYEAF_DISABLED
    ;;
status)
    [ -d "$STATE" ] || die STATE_MISSING
    echo "STATE $STATE"
    echo "ENABLED $([ -f "$STATE/enabled" ] && echo yes || echo no)"
    echo "UNIT $(unit_exec)"
    sh "$STATE/verify-payload.sh" "$STATE" && echo "PAYLOAD verified" || die STATE_VERIFY_FAILED
    ;;
rollback)
    unit_restore || die UNIT_RESTORE_FAILED
    rm -f "$STATE/enabled"
    reload
    echo "EYEAF_ROLLBACK_OK unit restored; $STATE kept for inspection"
    ;;
*)
    printf 'EYEAF_ERROR reason=INVALID_COMMAND\n'; exit 2 ;;
esac

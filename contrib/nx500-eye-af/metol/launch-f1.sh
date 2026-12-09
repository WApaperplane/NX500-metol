#!/bin/sh
# Portrait6 F1 launcher — no snapshot, no `armed`.
#
# 与原 launch.sh 的区别只有一处判据：原版要求 `$state/armed` 里的 boot_id
# 与本次启动不同（即"快照恢复后的第一次启动"），本版要求 `$state/enabled`
# 存在（安装器写入，删掉即下次启动回原厂）。其余门都在：库在位且非链接、
# verify-payload.sh 整包哈希、App 指纹白名单。
#
# 不调用 claim.arm：它以 O_EXCL 写 $state/launch-claim，只能成功一次，
# 与"每次启动都注入"的语义冲突。回执改为 append 的 $state/launch.log。
#
# 安全边界：这是"无需 rescue 即常驻预载"，与原审阅骨架的模型不同。
# 装前必须整包校验；出问题用 `eyeaf-install.sh disable` 或删 enabled。
state=/opt/usr/nx-ks/eyeaf
lib=$state/nxl-eye-af.so
app=/usr/apps/com.samsung.di-camera-app/bin/di-camera-app
BB=/opt/usr/nx-ks/busybox
[ -x "$BB" ] || BB=busybox
identity=

eligible() {
    [ -f "$lib" ] && [ ! -L "$lib" ] || return 1
    [ -f "$state/enabled" ] && [ ! -L "$state/enabled" ] || return 1
    identity=$("$BB" sha256sum "$app" 2>/dev/null) || return 1
    case "${identity%% *}" in
        55dcc78143724435a2e38b9e0d809960bd728668634bbcf7532ce137f882eb04|\
        ec3951233eb81af69f4461cc2e8c44d247ec03f4467305cd8200b11f7f61bca4) ;;
        *) return 1 ;;
    esac
    /bin/sh "$state/verify-payload.sh" "$state" || return 1
}

note_launch() {
    boot=$(cat /proc/sys/kernel/random/boot_id 2>/dev/null)
    now=$("$BB" date '+%Y-%m-%d %H:%M:%S' 2>/dev/null)
    printf '%s boot=%s app=%s lib=%s\n' "${now:-?}" "${boot:-?}" "${identity%% *}" "$lib" \
        >>"$state/launch.log" 2>/dev/null
}

cd / || exit 1
# ★ 这里没有"崩溃兜底"：exec 成功后 shell 已经没了，控制权完全交给 App。
#    LD_PRELOAD 的库如果只是加载失败，glibc 会告警并继续跑 App（等于回原厂）；
#    如果是加载成功后运行期崩溃，App 会跟着死，这个脚本没有机会回到最后一行。
#    unit 的 Restart=always 是注释掉的，所以崩了不会自愈，表现就是黑屏。
#    能做的只有：删 $STATE/enabled（影响下一次启动）或用 SD 救援包还原 unit。
if eligible; then
    note_launch
    LD_PRELOAD=$lib exec "$app" "$@"
fi
exec "$app" "$@"

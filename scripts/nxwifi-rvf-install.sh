#!/bin/sh
# nxwifi-rvf-install.sh — 把 RVF 0.4.1 载荷装进 /opt/usr/nx-lut-lite（替换旧版）
#
# 为什么是「替换」而不是「并存」：nxl-wifi-radio / nxl-wifi-server 把安装路径
# 编译期固定在 /opt/usr/nx-lut-lite，两个版本不能同时满足各自的身份检查。
# 旧接口契约已由 tools/extensions/check_rvf041_compat.py 静态证明是新版的子集。
#
# 状态：**未上机**。本脚本只做文件搬运与哈希校验，不启停任何服务。
#
# 用法：
#   nxwifi-rvf-install.sh check     只读：源载荷完整性与目标现状
#   nxwifi-rvf-install.sh install   备份被覆盖文件 → 逐项写入 → 复核
#   nxwifi-rvf-install.sh rollback  还原被覆盖文件
#   nxwifi-rvf-install.sh status    目标文件是否与清单逐项一致
#
# 退出码：0 成功 / 1 校验失败 / 2 用法错误
set -u
BB=${NX_RVF_BUSYBOX:-/opt/usr/nx-ks/busybox}
SRC=${NX_RVF_SRC:-/opt/usr/nx-ks/metol-extensions/rvf041}
DST=${NX_RVF_DST:-/opt/usr/nx-lut-lite}
BACKUP=$DST/.replaced
MANIFEST=data/wifi.manifest
RUNTIME="bin/nxl-wifi-server bin/nxl-wifi-radio bin/nxl-fileops \
wireless/cfg80211-cn-low5g.ko wireless/web/index.html wireless/web/app.js \
wireless/web/extra.js process.sh wifi.sh $MANIFEST"

die() { printf 'RVF_INSTALL_ERROR reason=%s\n' "$1"; exit "${2:-1}"; }

sha() {
    if [ -x "$BB" ]; then
        "$BB" sha256sum "$1" 2>/dev/null | awk '{print $1}'
    else
        sha256sum "$1" 2>/dev/null | awk '{print $1}'
    fi
}

# 清单里的哈希：`<sha256> <leaf>`，叶子必须落在已知运行时集合内
manifest_sha() {
    [ -f "$SRC/$MANIFEST" ] || return 1
    while IFS=' ' read -r h leaf extra; do
        [ -z "$h" ] && continue
        [ -z "$extra" ] && [ ${#h} -eq 64 ] || return 1
        [ "$leaf" = "$1" ] && { printf '%s\n' "$h"; return 0; }
    done < "$SRC/$MANIFEST"
    return 1
}

check_src() {
    n=$(grep -c '^[0-9a-f]\{64\} ' "$SRC/$MANIFEST" 2>/dev/null | head -1)
    case "$n" in ''|*[!0-9]*) n=0 ;; esac
    [ "$n" -eq 7 ] || die "RVF_MANIFEST_INCOMPLETE:$n"
    for f in $RUNTIME; do
        [ -f "$SRC/$f" ] && [ ! -L "$SRC/$f" ] || die "RVF_SRC_INCOMPLETE:$f"
    done
    for f in $RUNTIME; do
        case "$f" in
            bin/nxl-wifi-server|bin/nxl-wifi-radio|wireless/*.ko|wireless/web/*|process.sh)
                want=$(manifest_sha "$f") || die "RVF_MANIFEST_ENTRY_MISSING:$f"
                got=$(sha "$SRC/$f")
                [ "$want" = "$got" ] || die "RVF_SRC_HASH_MISMATCH:$f"
                ;;
        esac
    done
    # 清单本身也要覆盖全部 manifest 项，不能少行
    echo RVF_SRC_OK
}

put() {   # put <相对路径>：先写临时件，校验后替换（exFAT 上不 mv 覆盖同名）
    f=$1
    case "$f" in */*) mkdir -p "$DST/${f%/*}" 2>/dev/null ;;
esac
    case "$f" in */*) [ -d "$DST/${f%/*}" ] || die "RVF_DST_UNWRITABLE:${f%/*}" ;; esac
    tmp="$DST/$f.new.$$"
    cp "$SRC/$f" "$tmp" 2>/dev/null || { rm -f "$tmp"; die "RVF_WRITE_FAILED:$f"; }
    chmod "${2:-644}" "$tmp" 2>/dev/null
    [ "$(sha "$tmp")" = "$(sha "$SRC/$f")" ] || { rm -f "$tmp"; die "RVF_WRITE_SHORT:$f"; }
    mv -f "$tmp" "$DST/$f" 2>/dev/null || { rm -f "$tmp"; die "RVF_PUBLISH_FAILED:$f"; }
}

case "${1:-status}" in
check)
    check_src
    printf 'dst=%s exists=%s backup=%s\n' "$DST" \
        "$([ -d "$DST" ] && echo yes || echo no)" \
        "$([ -d "$BACKUP" ] && echo yes || echo no)"
    ;;
install)
    check_src
    mkdir -p "$BACKUP" || die RVF_BACKUP_UNWRITABLE
    # 备份所有「将被覆盖」的文件，不只是二进制：网页、process.sh、wifi.sh、
    # manifest 都会被换。只备三个二进制的话，回滚后旧 bin 配新网页/新清单，
    # 既可能被哈希门拒绝，也可能行为不兼容。
    # 记录一份清单，回滚时用它区分"原本有（还原）"和"原本没有（删除）"。
    # 仅在首次安装（无 .inventory）时记录原始基线并备份，重复 install 不覆盖初始快照，
    # 避免二次安装把原 absent 的新文件记成 present 而破坏 rollback。
    if [ ! -f "$BACKUP/.inventory" ]; then
        inv_tmp="$BACKUP/.inventory.new.$$"
        : >"$inv_tmp" || die RVF_BACKUP_UNWRITABLE
        for f in $RUNTIME; do
            if [ -f "$DST/$f" ] && [ ! -L "$DST/$f" ]; then
                printf 'present %s\n' "$f" >>"$inv_tmp"
                if [ ! -f "$BACKUP/$f" ]; then
                    case "$f" in */*) mkdir -p "$BACKUP/${f%/*}" 2>/dev/null ;; esac
                    cp "$DST/$f" "$BACKUP/$f" || { rm -f "$inv_tmp"; die "RVF_BACKUP_FAILED:$f"; }
                    [ "$(sha "$BACKUP/$f")" = "$(sha "$DST/$f")" ] || { rm -f "$inv_tmp"; die "RVF_BACKUP_SHORT:$f"; }
                fi
            else
                printf 'absent %s\n' "$f" >>"$inv_tmp"
            fi
        done
        mv -f "$inv_tmp" "$BACKUP/.inventory" || { rm -f "$inv_tmp"; die RVF_BACKUP_UNWRITABLE; }
    fi
    for f in $RUNTIME; do
        case "$f" in
            bin/*|wifi.sh) put "$f" 755 ;;
            *) put "$f" 644 ;;
        esac
    done
    # 落盘后再复核，避免只信写入路径
    for f in $RUNTIME; do
        case "$f" in
            bin/nxl-wifi-server|bin/nxl-wifi-radio|wireless/*.ko|wireless/web/*|process.sh)
                want=$(manifest_sha "$f") || die "RVF_MANIFEST_ENTRY_MISSING:$f"
                [ "$want" = "$(sha "$DST/$f")" ] || die "RVF_POSTCHECK_MISMATCH:$f"
                ;;
        esac
    done
    echo RVF_INSTALL_OK
    ;;
rollback)
    [ -d "$BACKUP" ] || die RVF_NO_BACKUP
    [ -f "$BACKUP/.inventory" ] || die RVF_NO_INVENTORY
    n=0
    while read -r state f; do
        [ -n "${f:-}" ] || continue
        case "$f" in */*) mkdir -p "$DST/${f%/*}" 2>/dev/null ;; esac
        if [ "$state" = present ]; then
            [ -f "$BACKUP/$f" ] || die "RVF_BACKUP_MISSING:$f"
            tmp="$DST/$f.restore.$$"
            cp "$BACKUP/$f" "$tmp" || die "RVF_ROLLBACK_WRITE:$f"
            case "$f" in
                bin/*|wifi.sh) chmod 755 "$tmp" 2>/dev/null ;;
                *) chmod 644 "$tmp" 2>/dev/null ;;
            esac
            [ "$(sha "$tmp")" = "$(sha "$BACKUP/$f")" ] || { rm -f "$tmp"; die "RVF_ROLLBACK_SHORT:$f"; }
            mv -f "$tmp" "$DST/$f" || { rm -f "$tmp"; die "RVF_ROLLBACK_PUBLISH:$f"; }
        else
            # 安装时原本不存在 => 回滚要把它删掉，否则留下半套新版
            rm -f "$DST/$f" 2>/dev/null
        fi
        n=$((n + 1))
    done <"$BACKUP/.inventory"
    [ "$n" -gt 0 ] || die RVF_NO_BACKUP
    echo "RVF_ROLLBACK_OK files=$n"
    ;;
status)
    [ -d "$DST" ] || die RVF_DST_MISSING
    bad=0
    for f in $RUNTIME; do
        case "$f" in
            bin/nxl-wifi-server|bin/nxl-wifi-radio|wireless/*.ko|wireless/web/*|process.sh)
                want=$(manifest_sha "$f") || { echo "manifest_missing $f"; bad=1; continue; }
                got=$(sha "$DST/$f")
                [ "$want" = "$got" ] || { echo "mismatch $f"; bad=1; }
                ;;
            *) [ -f "$DST/$f" ] || { echo "missing $f"; bad=1; } ;;
        esac
    done
    [ "$bad" -eq 0 ] && echo RVF_STATUS_OK || exit 1
    ;;
*)
    printf 'RVF_INSTALL_ERROR reason=RVF_INVALID_COMMAND\n'; exit 2 ;;
esac

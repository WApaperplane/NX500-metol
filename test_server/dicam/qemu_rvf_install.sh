#!/bin/bash
# QEMU 用户态跑 rvf041 的两件脚本：会话入口与替换安装器。
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
BINDIR=/opt/nxks2/applets
LIB=/opt/nxks2/rootfs-112/lib:/opt/nxks2/rootfs-112/usr/lib
FAIL=0
guest() { LD_LIBRARY_PATH=$LIB PATH=$BINDIR:/usr/bin:/bin "$@"; }
ok()  { echo "PASS $*"; }
bad() { echo "FAIL $*"; FAIL=1; }

T=/opt/nxks2/rvf-q
rm -rf "$T"; mkdir -p "$T/fake/bin" "$T/fake/wireless/web" "$T/run"
cp "$REPO/scripts/nxwifi-rvf.sh" "$T/rvf.sh"
cp "$REPO/scripts/nxwifi-rvf-install.sh" "$T/inst.sh"

# 假 wifi.sh：状态里故意塞凭据，验证白名单
cat > "$T/fake/wifi.sh" <<'EOS'
#!/bin/sh
case "$1" in
 rvf-status)
   printf 'running=1\nconnected=1\nap_state=0\nip=192.168.1.5\nurl=http://192.168.1.5/\nssid_hex=4e58\npassword_hex=deadbeef\nmode=hotspot\nreason=OK\nend=1\n' ;;
 rvf)
   printf 'window=%s\nrunning=1\npassword_hex=secret\nend=1\n' "$2" ;;
 rvf-stop)
   printf 'ap_state=0\nrunning=0\nend=1\n' ;;
 *) echo unexpected >&2; exit 2 ;;
esac
EOS
chmod +x "$T/fake/wifi.sh"
printf 'stub' > "$T/fake/bin/nxl-wifi-server"
chmod +x "$T/fake/bin/nxl-wifi-server"

export NX_RVF_ROOT="$T/fake"
export NX_RVF_LOCK="$T/run/rvf.lock"
export NX_RVF_HOT_OWNER="$T/run/owner"
export NX_RVF_BUSYBOX="$BINDIR/busybox"

# 1) status 脱敏
out=$(guest "$BINDIR/sh" "$T/rvf.sh" status 2>&1)
case "$out" in
  *running=1*ip=192.168.1.5*) ok "status output" ;;
  *) bad "status: $out" ;;
esac
case "$out" in
  *password_hex*|*ssid_hex*|*deadbeef*) bad "credentials leaked" ;;
  *) ok "credentials scrubbed" ;;
esac

# 2) start 窗口校验
out=$(guest "$BINDIR/sh" "$T/rvf.sh" start abc 2>&1)
case "$out" in *RVF_WINDOW_UNAVAILABLE*) ok "non-numeric window refused" ;; *) bad "window: $out" ;; esac
out=$(guest "$BINDIR/sh" "$T/rvf.sh" start 73400321 2>&1)
case "$out" in *running=1*) ok "start ok" ;; *) bad "start: $out" ;; esac
case "$out" in *password_hex*|*secret*) bad "start leaked credentials" ;; *) ok "start scrubbed" ;; esac

# 3) 活 owner 冲突（用当前 shell 的 PID）
echo $$ > "$T/run/owner"
out=$(guest "$BINDIR/sh" "$T/rvf.sh" start 73400321 2>&1)
case "$out" in *RVF_CONFLICT_HOTSPOT_OWNER*) ok "live owner conflict (rc=3)" ;; *) bad "conflict: $out" ;; esac
rm -f "$T/run/owner"

# 4) stop 回读确认
out=$(guest "$BINDIR/sh" "$T/rvf.sh" stop 2>&1)
case "$out" in *ap_state=0*) ok "stop confirmed" ;; *) bad "stop: $out" ;; esac

# 5) 锁：占住后应 BUSY
guest "$BINDIR/sh" -c "exec 9>$T/run/rvf.lock; flock -n 9 && sleep 3" &
holder=$!
sleep 0.5
out=$(guest "$BINDIR/sh" "$T/rvf.sh" status 2>&1)
case "$out" in *RVF_BUSY*) ok "lock held => RVF_BUSY" ;; *) bad "lock: $out" ;; esac
kill $holder 2>/dev/null; wait $holder 2>/dev/null

# 6) 安装器：真实 rvf041 载荷 → 临时 DST
export NX_RVF_SRC="$REPO/metol-extensions/rvf041"
export NX_RVF_DST="$T/dst"
mkdir -p "$T/dst/bin"
printf 'old-server' > "$T/dst/bin/nxl-wifi-server"

out=$(guest "$BINDIR/sh" "$T/inst.sh" check 2>&1)
case "$out" in *RVF_SRC_OK*) ok "installer check" ;; *) bad "installer check: $out" ;; esac

out=$(guest "$BINDIR/sh" "$T/inst.sh" install 2>&1)
case "$out" in *RVF_INSTALL_OK*) ok "installer install" ;; *) bad "installer install: $out" ;; esac
[ -f "$T/dst/bin/nxl-wifi-server" ] && [ "$(guest "$BINDIR/sha256sum" "$T/dst/bin/nxl-wifi-server" | cut -d' ' -f1)" = "206fea60988b9cafe2c71bf5ae2d48022c24726f2ec97ab02df442da5b514a6b" ] \
    && ok "server replaced with 0.4.1" || bad "server content"
[ "$(cat "$T/dst/.replaced/bin/nxl-wifi-server" 2>/dev/null)" = "old-server" ] \
    && ok "old binary backed up" || bad "backup missing"
out=$(guest "$BINDIR/sh" "$T/inst.sh" status 2>&1)
case "$out" in *RVF_STATUS_OK*) ok "installer status" ;; *) bad "installer status: $out" ;; esac

out=$(guest "$BINDIR/sh" "$T/inst.sh" rollback 2>&1)
case "$out" in *RVF_ROLLBACK_OK*) ok "installer rollback" ;; *) bad "rollback: $out" ;; esac
[ "$(cat "$T/dst/bin/nxl-wifi-server")" = "old-server" ] && ok "rollback restored old binary" || bad "rollback content"

# 7) 篡改载荷必须拒绝（在临时副本上动手，不碰仓库）
rm -rf "$T/src2"; cp -a "$REPO/metol-extensions/rvf041" "$T/src2"
printf 'tampered' >> "$T/src2/bin/nxl-wifi-radio"
out=$(NX_RVF_SRC="$T/src2" guest "$BINDIR/sh" "$T/inst.sh" check 2>&1)
case "$out" in *HASH_MISMATCH*) ok "tampered payload refused" ;; *) bad "tamper: $out" ;; esac

echo "----"
[ "$FAIL" = 0 ] && echo "QEMU_RVF_RESULT PASS" || echo "QEMU_RVF_RESULT FAIL"
exit "$FAIL"

#!/bin/bash
# QEMU 用户态跑 eyeaf 安装器：全套命令用相机版 ARM BusyBox applet。
# 不碰相机、不 remount、不碰 systemd。
#
# 前置（已在 WSL 配好）：
#   ln -sf /opt/nxks2/rootfs-112/lib/ld-linux.so.3 /lib/ld-linux.so.3
#   busybox --install -s /opt/nxks2/applets
#   ARM 程序经 binfmt 直执行；库由 LD_LIBRARY_PATH 指到 rootfs
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
BINDIR=/opt/nxks2/applets
LIB=/opt/nxks2/rootfs-112/lib:/opt/nxks2/rootfs-112/usr/lib
FAIL=0

guest() { LD_LIBRARY_PATH=$LIB PATH=$BINDIR:/usr/bin:/bin "$@"; }
ok()   { echo "PASS $*"; }
bad()  { echo "FAIL $*"; FAIL=1; }

[ -e "$BINDIR/sh" ] || { echo "SETUP_FAIL no applets"; exit 1; }

# 1) guest 自检
self=$(guest "$BINDIR/sh" -c 'echo SELF_OK; sha256sum /etc/hostname | cut -c1-8' 2>&1)
case "$self" in
  *SELF_OK*) ok "guest self-check" ;;
  *) bad "guest self-check: $self"; exit 1 ;;
esac

T=/opt/nxks2/eyeaf-q
rm -rf "$T"; mkdir -p "$T/payload"
cp "$REPO/metol-extensions/portrait6/deploy/"* "$T/payload/" || { echo "SETUP_FAIL payload"; exit 1; }
cp "$REPO/scripts/eyeaf-install.sh" "$T/install.sh"
cp "$REPO/scripts/eyeaf-rescue.sh" "$T/rescue.sh"

cat > "$T/unit" <<'EOF'
[Unit]
Description=Samsung Camera App

[Service]
Type=simple
ExecStart=/usr/apps/com.samsung.di-camera-app/bin/di-camera-app --restore-mode=1
Restart=always

[Install]
WantedBy=multi-user.target
EOF
printf 'fake-app-body\n' > "$T/app"
PINS=$(guest "$BINDIR/sha256sum" "$T/app" | cut -d' ' -f1)

export NX_EYEAF_PAYLOAD="$T/payload"
export NX_EYEAF_STATE="$T/state"
export NX_EYEAF_UNIT="$T/unit"
export NX_EYEAF_APP="$T/app"
export NX_EYEAF_APP_PINS="$PINS"
export NX_EYEAF_BUSYBOX="$BINDIR/busybox"
export NX_EYEAF_NO_REMOUNT=1
export NX_EYEAF_NO_RELOAD=1
export NX_EYEAF_ALLOW_NO_SSH=1

# 2) check
out=$(guest "$BINDIR/sh" "$T/install.sh" check 2>&1)
case "$out" in
  *"PAYLOAD ok"*"APP pin ok"*) ok "check" ;;
  *) bad "check: $out" ;;
esac

# 3) install
out=$(guest "$BINDIR/sh" "$T/install.sh" install 2>&1)
case "$out" in
  *EYEAF_INSTALL_OK*) ok "install" ;;
  *) bad "install: $out" ;;
esac

grep -q "^ExecStart=/bin/sh $T/state/launch.sh --restore-mode=1$" "$T/unit" \
    && ok "unit ExecStart rewritten, args kept" || bad "unit ExecStart: $(grep '^ExecStart' "$T/unit" 2>/dev/null)"
[ "$(grep -c '^ExecStart=' "$T/unit")" = 1 ] && ok "single ExecStart" || bad "ExecStart count"
grep -q 'di-camera-app --restore-mode=1' "$T/unit.eyeaf.bak" 2>/dev/null \
    && ok "same-partition backup intact" || bad "sidecar backup"
[ -f "$T/state/enabled" ] && ok "enabled written" || bad "enabled missing"
[ -f "$T/state/nxl-eye-af.so" ] && ok "payload landed" || bad "payload missing"
[ -f "$T/state/wake.sh" ] && bad "wake.sh shipped into state (should be absent)" || ok "no wake.sh in payload"

# 4) 幂等
out=$(guest "$BINDIR/sh" "$T/install.sh" install 2>&1)
case "$out" in
  *EYEAF_INSTALL_OK*) ok "install idempotent" ;;
  *) bad "install #2: $out" ;;
esac
[ "$(grep -c 'launch.sh' "$T/unit")" = 1 ] && ok "no duplicate launcher line" || bad "duplicate launcher line"

# 5) status / disable / enable
out=$(guest "$BINDIR/sh" "$T/install.sh" status 2>&1)
case "$out" in
  *"ENABLED yes"*"PAYLOAD verified"*) ok "status" ;;
  *) bad "status: $out" ;;
esac
guest "$BINDIR/sh" "$T/install.sh" disable >/dev/null 2>&1
[ -f "$T/state/enabled" ] && bad "disable did not remove enabled" || ok "disable"
guest "$BINDIR/sh" "$T/install.sh" enable >/dev/null 2>&1
[ -f "$T/state/enabled" ] && ok "enable" || bad "enable"

# 6) rescue
out=$(guest "$BINDIR/sh" "$T/rescue.sh" restore 2>&1)
case "$out" in
  *EYEAF_RESCUE_OK*) ok "rescue restore" ;;
  *) bad "rescue: $out" ;;
esac
grep -q '^ExecStart=/usr/apps/com.samsung.di-camera-app/bin/di-camera-app --restore-mode=1$' "$T/unit" \
    && ok "unit back to stock" || bad "unit after rescue: $(grep '^ExecStart' "$T/unit" 2>/dev/null)"

# 7) 坏启动器必须拦在 unit 之前
printf '#!/bin/sh\nif then fi\n' > "$T/payload/launch.sh"
before=$(guest "$BINDIR/sha256sum" "$T/unit" | cut -d' ' -f1)
out=$(guest "$BINDIR/sh" "$T/install.sh" install 2>&1)
case "$out" in
  *PAYLOAD_INVALID*|*LAUNCHER_SYNTAX*) ok "broken launcher refused" ;;
  *) bad "broken launcher not refused: $out" ;;
esac
after=$(guest "$BINDIR/sha256sum" "$T/unit" | cut -d' ' -f1)
[ "$before" = "$after" ] && ok "unit untouched on refusal" || bad "unit changed on refusal"

echo "----"
[ "$FAIL" = 0 ] && echo "QEMU_EYEAF_RESULT PASS" || echo "QEMU_EYEAF_RESULT FAIL"
exit "$FAIL"

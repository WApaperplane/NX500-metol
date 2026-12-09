#!/bin/bash
# 交叉编译 X 现场勘察/注入小工具（相机 ABI：armv5t softfp + glibc 2.13）
#   xprobe.arm  只读：焦点、窗口树、键码映射、XTEST 可用性
#   fakekey.arm 注入：单个键码按下+抬起
# 编译口径与 build-fakeclick.sh 完全一致。
set -euo pipefail
RF=${NXUI_ROOTFS:-/opt/nxks2/rootfs-112}
cd "$(dirname "$0")"
INC=../test_server/nxui/out/deps/usr/include
CRT=../test_server/filmlab/src/crt0_arm.S

COMMON="-std=c99 -O0 -Wall -I$INC
    -U_TIME_BITS -D_TIME_BITS=32 -U_FILE_OFFSET_BITS -D_FILE_OFFSET_BITS=32
    -mfloat-abi=soft -fno-pic -no-pie
    -nostdlib -nostartfiles -Wl,-e,_start -Wl,--dynamic-linker=/lib/ld-linux.so.3
    -Wl,--allow-shlib-undefined -Wl,-rpath-link,$RF/usr/lib -Wl,-rpath-link,$RF/lib"

# shellcheck disable=SC2086
arm-linux-gnueabi-gcc $COMMON \
    xprobe.c "$CRT" "$RF/usr/lib/libX11.so.6" "$RF/usr/lib/libXtst.so.6" \
    "$RF/lib/libc-2.13.so" -lgcc -o xprobe.arm

# shellcheck disable=SC2086
arm-linux-gnueabi-gcc $COMMON \
    fakekey.c "$CRT" "$RF/usr/lib/libX11.so.6" "$RF/usr/lib/libXtst.so.6" \
    "$RF/lib/libc-2.13.so" -lgcc -o fakekey.arm

# shellcheck disable=SC2086
arm-linux-gnueabi-gcc $COMMON \
    xshot.c "$CRT" "$RF/usr/lib/libX11.so.6" \
    "$RF/lib/libc-2.13.so" -lgcc -o xshot.arm

for f in xprobe.arm fakekey.arm xshot.arm; do
    echo "--- $f"
    arm-linux-gnueabi-readelf -d "$f" | grep NEEDED
    ls -lh "$f" | awk '{print $5, $9}'
done

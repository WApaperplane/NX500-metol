#!/bin/sh
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$HERE/../.." && pwd)
NX_CC=${NX_CC:-arm-linux-gnueabi-gcc}
mkdir -p "$ROOT/scripts/nx-rc/thumb"
"$NX_CC" -O2 -Wall -Wextra -Werror -nostdlib -static -fno-builtin \
    -fno-stack-protector -fno-pic -no-pie -fomit-frame-pointer \
    -marm -mfloat-abi=soft -Wl,-e,_start \
    -o "$ROOT/scripts/nx-rc/thumb/nxrange.arm" "$HERE/nxrange.c" -lgcc
sha256sum "$ROOT/scripts/nx-rc/thumb/nxrange.arm"
ls -l "$ROOT/scripts/nx-rc/thumb/nxrange.arm"

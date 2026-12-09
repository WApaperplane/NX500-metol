#!/bin/sh
# Read-only check for Reframe V1.53's LUT switch. No writes to camera memory.
# Arguments allow a test harness to supply a fake busybox and library path.
bb=${1:-/opt/usr/nx-ks/busybox}
library=${2:-/usr/lib/libnx500_native_features.so}
[ -f "$library" ] || exit 0
signature=$($bb devmem 0x80051b14 32 2>/dev/null) || {
  echo 'REJECT: cannot read Reframe LUT signature' >&2; exit 1;
}
case "$signature" in 0x43503150|0X43503150) ;; *)
  echo 'REJECT: unsupported or inactive Reframe P7; LUT state unknown' >&2; exit 1;;
esac
state=$($bb devmem 0x80051b10 32 2>/dev/null) || {
  echo 'REJECT: cannot read Reframe LUT state' >&2; exit 1;
}
case "$state" in
  0x00000000|0X00000000) exit 0;;
  0x80b85000|0x80B85000|0X80B85000) echo 'REJECT: close Reframe picture wizard LUT coverage first' >&2;;
  *) echo 'REJECT: unknown Reframe LUT state' >&2;;
esac
exit 1

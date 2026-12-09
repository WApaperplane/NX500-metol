#!/bin/sh
set -eu
base=${1:-/opt/usr/nx-ks/eyeaf}
test -d "$base" && test ! -L "$base" || exit 1
hash_file() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1"; else /opt/usr/nx-ks/busybox sha256sum "$1"; fi; }
test -f "$base/nxl-eye-af.so" && test ! -L "$base/nxl-eye-af.so" || exit 1
actual=$(hash_file "$base/nxl-eye-af.so") || exit 1
[ "${actual%% *}" = 105e71cb2247705be2f833890c335f83a85856499bb48dcf29f655b37188e1c4 ] || exit 1
test -f "$base/launch.sh" && test ! -L "$base/launch.sh" || exit 1
actual=$(hash_file "$base/launch.sh") || exit 1
[ "${actual%% *}" = 094b6a5c9ee7f2204cb4c2bc67563b1f474be99b45ea90eb975c0f55fda425c7 ] || exit 1
test -f "$base/LICENSE" && test ! -L "$base/LICENSE" || exit 1
actual=$(hash_file "$base/LICENSE") || exit 1
[ "${actual%% *}" = 0d96a4ff68ad6d4b6f1f30f713b18d5184912ba8dd389f86aa7710db079abcb0 ] || exit 1
test -f "$base/YUNET-LICENSE.txt" && test ! -L "$base/YUNET-LICENSE.txt" || exit 1
actual=$(hash_file "$base/YUNET-LICENSE.txt") || exit 1
[ "${actual%% *}" = a29cf9ac4111ab45c060e52a6817f1361ba463067d4ba4d036b0c2d151cc7700 ] || exit 1
test -f "$base/YUNET.md" && test ! -L "$base/YUNET.md" || exit 1
actual=$(hash_file "$base/YUNET.md") || exit 1
[ "${actual%% *}" = 5d2dcaaa7173da49cf9f30143707bae66b1d0775c40ee9a09f0e23411349a227 ] || exit 1

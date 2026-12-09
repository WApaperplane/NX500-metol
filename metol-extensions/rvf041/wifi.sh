#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
set -eu
D=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
export NX_LUT_ROOT=$D
. "$D/process.sh"
nxl_require_normal_mode || exit 1
OPS=$D/bin/nxl-fileops
OPS_SHA=c5ab4fad18a3908f2c90058665b158c925267d88dd9c2e01c349fa9b149d759d
WIFI_SERVER_SHA=206fea60988b9cafe2c71bf5ae2d48022c24726f2ec97ab02df442da5b514a6b
RADIO=$D/bin/nxl-wifi-radio
RADIO_SHA=88bd1ac3b2bf982f4b2f2c12ab116376e5cf3657db2b2fd816b1967e50389322
RADIO_TABLE_SHA=2c8ef0dd538d667af281312a8f6f2241de566bde59b97759f51f177c788789fe
WIFI_MANIFEST_SHA=99ba6bcd73c3424ab4eee2ac7315c9e09d3392c12298e50d80161a5af9a9b627
BIN=$D/bin/nxl-wifi-server
fail() {
 printf 'NXL_WIFI_ERROR1\nphase=%s\nreason=%s\nfile=%s\nexpected=%s\nactual=%s\nend=NXL_WIFI_ERROR_END1\n' "$1" "$2" "$3" "${4:-}" "${5:-}" >&2
 exit 1
}
[ -f "$OPS" ] && [ ! -L "$OPS" ] && [ -x "$OPS" ] || fail CHECKSUM_TOOL CHECKSUM_TOOL_UNAVAILABLE bin/nxl-fileops
actual=$("$OPS" sha256 "$OPS") || fail CHECKSUM_TOOL CHECKSUM_TOOL_UNAVAILABLE bin/nxl-fileops
[ "$actual" = "$OPS_SHA" ] || fail CHECKSUM_TOOL CHECKSUM_TOOL_MISMATCH bin/nxl-fileops "$OPS_SHA" "$actual"
check_file() {
 phase=$1;expected=$2;leaf=$3
 [ -f "$D/$leaf" ] && [ ! -L "$D/$leaf" ] || fail "$phase" WIFI_COMPONENT_MISSING "$leaf" "$expected"
 actual=$("$OPS" sha256 "$D/$leaf") || fail "$phase" WIFI_COMPONENT_UNREADABLE "$leaf" "$expected"
 [ "$actual" = "$expected" ] || fail "$phase" WIFI_COMPONENT_MISMATCH "$leaf" "$expected" "$actual"
}
stop_radio() {
 if "$RADIO" --stop >/dev/null;then return;fi
 fail RADIO_STOP RADIO_RESTORE_UNCONFIRMED bin/nxl-wifi-radio
}
stop_album() {
 mode=$1
 check_file RADIO_BINARY "$RADIO_SHA" bin/nxl-wifi-radio
 # Close the owned web server and original AP before releasing the 5 GHz
 # lease. A quiet AP can still be completing an OEM state transition.
 if native=$("$BIN" --stop);then
  :
 elif printf '%s\n' "$native" | grep -Eq '^reason=(WEB_STOP_PENDING|HOTSPOT_STATE_UNAVAILABLE|HOTSPOT_STOP_STATE_UNAVAILABLE|HOTSPOT_STOP_PENDING)$';then
  native=$("$BIN" --stop) || :
 fi
 # Report only the reason. The status block can contain Wi-Fi credentials.
 printf '%s\n' "$native" | grep -E '^reason=[A-Z0-9_]+$' >&2 || :
 if [ "$mode" = hotspot24 ];then
  "$RADIO" --stock-album-ready || fail RADIO_STOP STOCK_RADIO_UNCONFIRMED bin/nxl-wifi-radio
 else
  stop_radio
 fi
 for attempt in 1 2 3;do
  final=$("$BIN" --status) || return 1
  if printf '%s\n' "$final" | grep -Fxq 'ap_state=0';then
   printf '%s\n' "$final"
   return 0
  fi
  if [ "$attempt" != 3 ];then sleep 0.2;fi
 done
 printf '%s\n' "$final"
 return 1
}
# Verified stopping never depends on the webpage's state.
check_file SERVICE_BINARY "$WIFI_SERVER_SHA" bin/nxl-wifi-server
[ -x "$BIN" ] || fail SERVICE_BINARY WIFI_COMPONENT_NOT_EXECUTABLE bin/nxl-wifi-server
case "${1:-status}" in
 rvf-status) exec "$BIN" --rvf-status;;
 rvf-stop) exec "$BIN" --rvf-stop;;
esac
if [ "${1:-status}" = stop ];then
 case "${2:-hotspot}" in
  hotspot|hotspot24) stop_album "${2:-hotspot}"; exit $?;;
  *) fail RADIO_STOP WIFI_INVALID_COMMAND;;
 esac
fi
if [ "${1:-status}" = status ];then exec "$BIN" --status;fi
manifest=$D/data/wifi.manifest
[ -f "$manifest" ] && [ ! -L "$manifest" ] || fail MANIFEST WIFI_MANIFEST_INVALID data/wifi.manifest
check_file MANIFEST "$WIFI_MANIFEST_SHA" data/wifi.manifest
seen_server=0;seen_process=0;seen_index=0;seen_app=0;seen_radio=0;seen_table=0;seen_extra=0
while IFS=' ' read -r expected leaf extra;do
 [ -z "$extra" ] && [ "${#expected}" = 64 ] || fail MANIFEST WIFI_MANIFEST_INVALID data/wifi.manifest
 case "$expected" in *[!0-9a-f]*) fail MANIFEST WIFI_MANIFEST_INVALID data/wifi.manifest;;esac
 case "$leaf" in
  bin/nxl-wifi-server) [ "$seen_server" = 0 ] && [ "$expected" = "$WIFI_SERVER_SHA" ] || fail MANIFEST WIFI_MANIFEST_INVALID "$leaf";seen_server=1;;
  bin/nxl-wifi-radio) [ "$seen_radio" = 0 ] && [ "$expected" = "$RADIO_SHA" ] || fail MANIFEST WIFI_MANIFEST_INVALID "$leaf";seen_radio=1;;
  wireless/cfg80211-cn-low5g.ko) [ "$seen_table" = 0 ] && [ "$expected" = "$RADIO_TABLE_SHA" ] || fail MANIFEST WIFI_MANIFEST_INVALID "$leaf";seen_table=1;;
  process.sh) [ "$seen_process" = 0 ] || fail MANIFEST WIFI_MANIFEST_INVALID "$leaf";seen_process=1;;
  wireless/web/index.html) [ "$seen_index" = 0 ] || fail MANIFEST WIFI_MANIFEST_INVALID "$leaf";seen_index=1;;
  wireless/web/app.js) [ "$seen_app" = 0 ] || fail MANIFEST WIFI_MANIFEST_INVALID "$leaf";seen_app=1;;
  wireless/web/extra.js) [ "$seen_extra" = 0 ] || fail MANIFEST WIFI_MANIFEST_INVALID "$leaf";seen_extra=1;;
  *) fail MANIFEST WIFI_MANIFEST_INVALID "$leaf";;
 esac
 check_file RESOURCE "$expected" "$leaf"
done < "$manifest"
[ "$seen_server$seen_process$seen_index$seen_app$seen_radio$seen_table$seen_extra" = 1111111 ] || fail MANIFEST WIFI_MANIFEST_INVALID data/wifi.manifest
case "${1:-status}" in
 rvf)
  case "${2:-}" in ''|*[!0-9]*) echo RVF_WINDOW_UNAVAILABLE >&2;exit 1;;esac
  "$BIN" --rvf-serve "$D/wireless/web" "$2" </dev/null >/dev/null 2>&1 &
  child=$!;i=0
  while [ "$i" -lt 50 ];do
   if current=$("$BIN" --rvf-status "$child");then printf '%s\n' "$current";exit 0;fi
   kill -0 "$child" 2>/dev/null || break
   sleep 0.1;i=$((i+1))
  done
  kill "$child" 2>/dev/null || :
  echo RVF_START_FAILED >&2
  exit 1
  ;;
 status) exec "$BIN" --status;;
 connect) exec "$BIN" --connect;;
 hotspot|hotspot24|start)
  if [ "$1" = hotspot24 ];then
   "$RADIO" --stock-album-ready || fail RADIO_PREPARE STOCK_RADIO_UNCONFIRMED bin/nxl-wifi-radio
   "$BIN" --web-stop >/dev/null || exit 1
   if current=$("$BIN" --hotspot-start-24);then :;else
    result=$?
    "$BIN" --stop >/dev/null || fail HOTSPOT_STOP HOTSPOT_RESTORE_UNCONFIRMED bin/nxl-wifi-server
    printf '%s\n' "$current";exit "$result"
   fi
  elif [ "$1" = hotspot ];then
   "$BIN" --web-stop >/dev/null || exit 1
   if "$RADIO" --prepare;then :;else
    fail RADIO_PREPARE FIVE_GHZ_PREPARE_FAILED bin/nxl-wifi-radio
   fi
   if current=$("$BIN" --hotspot-start);then :;else
    result=$?
    stop_radio
    printf '%s\n' "$current";exit "$result"
   fi
   if ! "$RADIO" --confirm-profile;then
    stop_radio
    fail RADIO_PROFILE ACTIVE_PROFILE_48_40_UNCONFIRMED bin/nxl-wifi-radio
   fi
  fi
  old=$("$BIN" --status) || old=
  case "$old" in *'running=1'*) printf '%s\n' "$old";exit 0;;esac
  case "$old" in
   *'connected=1'*)
    "$BIN" --serve "$D/wireless/web" </dev/null >/dev/null 2>&1 &
    child=$!;i=0
    while [ "$i" -lt 20 ];do
     current=$("$BIN" --status) || break
     case "$current" in *'running=1'*) printf '%s\n' "$current";exit 0;;esac
     kill -0 "$child" 2>/dev/null || break
     sleep 0.1;i=$((i+1))
    done
    ;;
  esac
  if [ "$1" = hotspot ];then stop_radio;fi
  "$BIN" --stop >/dev/null || fail HOTSPOT_STOP HOTSPOT_RESTORE_UNCONFIRMED bin/nxl-wifi-server
  echo WIFI_START_FAILED >&2
  "$BIN" --status
  exit 1
  ;;
 *) echo WIFI_INVALID_COMMAND >&2;exit 2;;
esac

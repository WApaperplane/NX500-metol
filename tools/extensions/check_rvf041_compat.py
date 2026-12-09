#!/usr/bin/env python3
"""静态比对 nx-lut-lite 旧版与 0.4.1 (rvf041) 的接口契约。

判据不是「两个二进制的字符串表相同」，而是：
    「Metol 现有脚本实际调用的每个 --verb、实际解析的每个 key=，
      新版是否仍然提供」。

旧版脚本（scripts/nx-rc/wifi/*.sh）是契约的唯一出处；二进制字符串表的
整体差异只作参考输出（processed / informational），不作硬判据。
不执行相机二进制，不访问设备。

用法：
    python tools/extensions/check_rvf041_compat.py
    python tools/extensions/check_rvf041_compat.py --require rvf-serve rvf-status rvf-stop
    python tools/extensions/check_rvf041_compat.py --json

退出码：0 = 契约项全部存在；1 = 有缺失或文件不可读。
"""
import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

OLD = {
    "server": ROOT / "scripts/nx-rc/wifi/bin/nxl-wifi-server",
    "radio": ROOT / "scripts/nx-rc/wifi/bin/nxl-wifi-radio",
}
NEW = {
    "server": ROOT / "metol-extensions/rvf041/bin/nxl-wifi-server",
    "radio": ROOT / "metol-extensions/rvf041/bin/nxl-wifi-radio",
}
CONTRACT_SOURCES = [
    ROOT / "scripts/nx-rc/wifi/nxwifi.sh",
    ROOT / "scripts/nx-rc/wifi/ap-reset.sh",
]
# 脚本以 `sed -n 's/^ip=//p'` 形式解析的键；只来自 server --status。
# 新增解析处必须同步这里，并注明出自哪个组件。
CONSUMED_KEYS = {"server": {"ip"}, "radio": set()}

VERB = re.compile(rb"^--[a-z][a-z0-9]*(?:-[a-z0-9]+)*$")
KEY = re.compile(rb"^[a-z][a-z0-9_]{1,24}=(?:%[-0-9.]*[sduxXc])*$")
# 状态键在二进制里是 printf 格式串（ip=%s），不是裸 `ip=`；两种形态都算。
STRING = re.compile(rb"[\x20-\x7e]{3,}")


def read(path):
    try:
        return path.read_bytes()
    except OSError as exc:
        raise SystemExit("RFV041_FILE_UNREADABLE %s (%s)" % (path, exc))


def strings(blob):
    return [m.group(0) for m in STRING.finditer(blob)]


def verbs(blob):
    return {s.decode() for s in strings(blob) if VERB.match(s)}


def keys(blob):
    # 取 `=` 之前的部分：ip=%s 与 ip= 都归到键名 "ip"
    return {s.split(b"=", 1)[0].decode() for s in strings(blob) if KEY.match(s)}


def contract_verbs():
    """按调用它的变量归类：`$SRV` 行归 server，`$RADIO` 行归 radio。

    脚本里出现、但归类不出的动词一律两个组件都要求（宁可多拦）。
    去掉 printf 拼接留下的尾横线。
    """
    both, per = set(), {"server": set(), "radio": set()}
    for path in CONTRACT_SOURCES:
        try:
            text = path.read_text(encoding="utf-8", errors="replace")
        except OSError as exc:
            raise SystemExit("RFV041_CONTRACT_UNREADABLE %s (%s)" % (path, exc))
        for line in text.splitlines():
            code = line.split("#", 1)[0]
            found = {m.rstrip("-") for m in
                     re.findall(r"--[a-z][a-z0-9]*(?:-[a-z0-9]+)*", code)}
            if not found:
                continue
            if "$SRV" in code or "$BIN" in code:
                per["server"] |= found
            elif "$RADIO" in code:
                per["radio"] |= found
            else:
                both |= found
    return {"server": both | per["server"], "radio": both | per["radio"]}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--require", nargs="*", default=[],
                    help="额外要求新版提供的动词（不带 -- 前缀）")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args(argv)

    required = contract_verbs()
    extra = {"--" + v.lstrip("-") for v in args.require}

    results = []
    for kind in ("server", "radio"):
        req = required[kind] | extra
        new = verbs(read(NEW[kind]))
        old = verbs(read(OLD[kind]))
        new_k = keys(read(NEW[kind]))
        old_k = keys(read(OLD[kind]))
        results.append({
            "component": kind,
            "required_verbs": sorted(req),
            "missing_required": sorted(req - new),
            "contract_keys": sorted(CONSUMED_KEYS[kind]),
            "missing_keys": sorted(CONSUMED_KEYS[kind] - new_k),
            # informational only: 字符串表整体差异不作判据
            "binary_only_missing_verbs": sorted((old - new) - req),
            "binary_verb_count": [len(old), len(new)],
            "binary_key_count": [len(old_k), len(new_k)],
        })

    if args.json:
        print(json.dumps(results, indent=2, ensure_ascii=False))
    else:
        print("contract verbs from: %s" % ", ".join(p.name for p in CONTRACT_SOURCES))
        for r in results:
            print("== %s ==" % r["component"])
            print("  contract keys: %s" % " ".join(r["contract_keys"]))
            if r["missing_required"]:
                print("  MISSING VERB: %s" % " ".join(r["missing_required"]))
            if r["missing_keys"]:
                print("  MISSING KEY : %s" % " ".join(r["missing_keys"]))
            if r["binary_only_missing_verbs"]:
                print("  info: 旧二进制有、新版无（未被脚本调用）: %s"
                      % " ".join(r["binary_only_missing_verbs"]))
            print("  info: 字符串表 verbs %d->%d keys %d->%d"
                  % (r["binary_verb_count"][0], r["binary_verb_count"][1],
                     r["binary_key_count"][0], r["binary_key_count"][1]))

    bad = any(r["missing_required"] or r["missing_keys"] for r in results)
    if not args.json:
        print("RESULT %s" % ("CONTRACT_BROKEN" if bad else "CONTRACT_OK"))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())

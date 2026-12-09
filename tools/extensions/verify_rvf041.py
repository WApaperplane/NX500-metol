#!/usr/bin/env python3
"""Verify the isolated RVF 0.4.1 payload without executing camera code.

Also checks, by default, that every CLI verb / status key the existing Metol
scripts use is still present in the 0.4.1 binaries (string-table comparison
only). Pass --no-contract to verify payload bytes alone.
"""
import argparse
import hashlib
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2] / 'metol-extensions/rvf041'
EXPECTED = {
    'bin/nxl-wifi-radio': '88bd1ac3b2bf982f4b2f2c12ab116376e5cf3657db2b2fd816b1967e50389322',
    'bin/nxl-wifi-server': '206fea60988b9cafe2c71bf5ae2d48022c24726f2ec97ab02df442da5b514a6b',
    'bin/nxl-fileops': 'c5ab4fad18a3908f2c90058665b158c925267d88dd9c2e01c349fa9b149d759d',
    'process.sh': 'cf0f12a1b5eba46ae9ec46c2d3b98ff16aed93582d29d378e157ea5d32589867',
    'wifi.sh': 'c812455623cac5ac5aa38b380b6a05492daa2623865f04be9863c1d236aa006b',
    'data/wifi.manifest': '99ba6bcd73c3424ab4eee2ac7315c9e09d3392c12298e50d80161a5af9a9b627',
    'wireless/cfg80211-cn-low5g.ko': '2c8ef0dd538d667af281312a8f6f2241de566bde59b97759f51f177c788789fe',
    'wireless/web/app.js': 'fafac7baa7b4821b4fb18ead1c10447fb885f57b5fc1f5695523d48d8de06cff',
    'wireless/web/extra.js': '9f6668ae6723fbf90eb2cd7fecc98b7555d00c5ded843b6aec0625b3f6b7ca12',
    'wireless/web/index.html': 'e8624f66c183f24941f12acdc2c2e2a4d8726815ba5e69b24cc59f5573fd4639',
    'source.sha256': 'fed682c88e5a3a155de6aeb1985e7ec233b468678dc766f2fd716d9a71cb31ac',
}


def verify(root):
    errors = []
    for name, expected in EXPECTED.items():
        path = root / name
        try:
            if path.is_symlink() or not path.is_file():
                raise OSError('missing or not a regular file')
            digest = hashlib.sha256(path.read_bytes()).hexdigest()
            if digest != expected:
                errors.append(f'{name}: sha256 mismatch')
        except OSError as exc:
            errors.append(f'{name}: {exc}')
    manifest = root / 'source.sha256'
    if not any(error.startswith('source.sha256:') for error in errors):
        seen = set()
        for line in manifest.read_text(encoding='utf-8').splitlines():
            try:
                digest, name = line.split('  ', 1)
                rel = Path(name)
                if (not name.startswith('src/') or rel.is_absolute() or '..' in rel.parts or
                        name in seen or len(digest) != 64 or any(c not in '0123456789abcdef' for c in digest)):
                    raise ValueError('invalid source manifest')
                seen.add(name)
                path = root / rel
                if path.is_symlink() or not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != digest:
                    errors.append(f'{name}: source missing or mismatch')
            except (ValueError, OSError):
                errors.append('source.sha256: invalid entry')
        if not seen:
            errors.append('source.sha256: no source entries')
    return errors


def contract_errors():
    """旧版脚本用到的动词/键是否仍在新版里（只比对字符串表，不执行）。"""
    checker = Path(__file__).with_name('check_rvf041_compat.py')
    run = subprocess.run([sys.executable, str(checker)],
                         capture_output=True, text=True)
    if run.returncode == 0:
        return []
    lines = (run.stdout or run.stderr).strip().splitlines()
    return ['contract: ' + (lines[-1] if lines else 'check_rvf041_compat failed')]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', nargs='?', type=Path, default=ROOT)
    parser.add_argument('--no-contract', action='store_true',
                        help='skip the old/new CLI contract comparison')
    args = parser.parse_args()
    errors = verify(args.root)
    if not args.no_contract:
        errors += contract_errors()
    if errors:
        for error in errors:
            print('FAIL', error)
        return 1
    extra = ' + CLI contract' if not args.no_contract else ''
    print(f'OK RVF 0.4.1: {len(EXPECTED)} pinned files verified{extra}')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())

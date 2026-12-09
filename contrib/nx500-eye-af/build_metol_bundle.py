#!/usr/bin/env python3
"""Create an offline Metol Eye payload with a pinned verifier; never install it.

Three backends share one deployment skeleton:

* ``out/nxl-eye-af-yunet.so``  -- upstream algorithm plus the 32x32 INT8 detector
* ``nxl-eye-af.so``            -- the unmodified upstream algorithm (EYE28)
* ``nxl-eye-af.so`` + ``--profile portrait6`` -- 0.4.1 YuNet state machine

``--launcher f1`` swaps ``metol/launch.sh`` for ``metol/launch-f1.sh``: the F1
launcher gates on ``$state/enabled`` instead of the snapshot-written ``armed``,
so it is meant to be installed without the rescue/snapshot machinery.
"""
import argparse
import hashlib
import json
import pathlib
import shutil

HERE = pathlib.Path(__file__).resolve().parent
DEFAULT_LIB = HERE / 'out/nxl-eye-af-yunet.so'
PROFILES = {'nxl-eye-af-yunet.so': 'eye-yunet32', 'nxl-eye-af.so': 'eye28-native'}
# 库名无法区分后端：portrait6 的产物同样叫 nxl-eye-af.so，按名字猜会记成
# eye28-native（"未改动的上游算法"），那是假账。这类库必须 --profile 显式指定。
KNOWN_PROFILES = ('eye28-native', 'eye-yunet32', 'portrait6')
YUNET_PROFILES = ('eye-yunet32', 'portrait6')
LAUNCHERS = {'legacy': 'metol/launch.sh', 'f1': 'metol/launch-f1.sh'}


def digest(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


def files_for(lib, profile, launcher):
    # 两个启动器带的文件不同：
    #   legacy 带 claim.arm / wake.sh / nx-eye-resume.service —— 快照与恢复门那一套；
    #   f1 一个都不带。F1 不写 claim（O_EXCL 只能成功一次），也不接休眠链
    #   （resume 时 App 不重新 exec，LD_PRELOAD 的库已在进程内存里，不需要 gate）。
    # 少带一个组件就少一个能被误启用的入口。
    files = {
        lib.name: lib,
        'launch.sh': HERE / LAUNCHERS[launcher],
        'LICENSE': HERE / 'LICENSE',
    }
    if launcher == 'legacy':
        files.update({
            'claim.arm': HERE / 'out/claim.arm',
            'wake.sh': HERE / 'metol/wake.sh',
            'nx-eye-resume.service': HERE / 'metol/nx-eye-resume.service',
            'di-camera-app.conf.example': HERE / 'metol/di-camera-app.conf.example',
        })
    # The YuNet notices describe a model that the native build does not contain.
    if profile in YUNET_PROFILES:
        files['YUNET-LICENSE.txt'] = HERE / 'model/YUNET-LICENSE.txt'
        files['YUNET.md'] = HERE / 'model/YUNET.md'
    return files


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--output', type=pathlib.Path, required=True)
    p.add_argument('--lib', type=pathlib.Path, default=DEFAULT_LIB,
                   help='library to ship; its file name selects the profile')
    p.add_argument('--profile', choices=KNOWN_PROFILES, default=None,
                   help='override the profile derived from the library file name')
    p.add_argument('--launcher', choices=sorted(LAUNCHERS), default='legacy',
                   help='legacy = snapshot/armed gate; f1 = enabled-file gate')
    p.add_argument('--target-root', default='/usr/local/lib/nx-eye-af',
                   help='installation prefix recorded in manifest and verifier')
    a = p.parse_args()
    out = a.output.resolve()
    lib = a.lib.resolve()
    if out.exists():
        raise SystemExit('Output already exists; choose a new directory')
    if lib.name not in PROFILES:
        raise SystemExit('Unsupported library name: ' + lib.name)
    profile = a.profile or PROFILES[lib.name]
    target_root = a.target_root.rstrip('/')
    FILES = files_for(lib, profile, a.launcher)
    missing = [str(path) for path in FILES.values() if not path.is_file()]
    if missing:
        raise SystemExit('Missing inputs: ' + ', '.join(missing))
    out.mkdir(parents=True)
    for name, source in FILES.items():
        shutil.copyfile(source, out / name)
    # 行尾归一：相机上的 sh 会把 \r 当成参数的一部分（`set -eu\r` → invalid option），
    # systemd 也不欢迎 CRLF。二进制（.so / .arm）不碰 —— 里面的 \r\n 只是巧合字节。
    for name in FILES:
        if name.endswith(('.so', '.arm')):
            continue
        p = out / name
        data = p.read_bytes()
        if b'\r\n' in data:
            p.write_bytes(data.replace(b'\r\n', b'\n'))
    hashes = {name: digest(out / name) for name in FILES}
    checks = ['#!/bin/sh', 'set -eu', f'base=${{1:-{target_root}}}',
              'test -d "$base" && test ! -L "$base" || exit 1',
              'hash_file() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1"; else /opt/usr/nx-ks/busybox sha256sum "$1"; fi; }']
    for name, h in hashes.items():
        checks += [f'test -f "$base/{name}" && test ! -L "$base/{name}" || exit 1',
                   f'actual=$(hash_file "$base/{name}") || exit 1',
                   f'[ "${{actual%% *}}" = {h} ] || exit 1']
    (out / 'verify-payload.sh').write_text('\n'.join(checks) + '\n', encoding='utf-8', newline='\n')
    manifest = {'schema': 1, 'upstream': 'WApaperplane/NX500-metol@4a64b061d41da0701f303646cea096daf61c0b93',
                'sha256': hashes, 'verifier_sha256': digest(out / 'verify-payload.sh')}
    manifest.update(schema_version=1, profile=profile, model='NX500', firmware='1.12',
                    target_root=target_root, launcher=a.launcher, camera_install_requested=False)
    manifest['files'] = [{'path': name, 'sha256': h,
                          'mode': '0755' if name.endswith(('.sh', '.arm')) else '0644'}
                         for name, h in hashes.items()]
    manifest['files'].append({'path': 'verify-payload.sh', 'sha256': manifest['verifier_sha256'], 'mode': '0755'})
    (out / 'manifest.json').write_text(
        json.dumps(manifest, indent=2, sort_keys=True) + '\n',
        encoding='utf-8', newline='\n')
    print(json.dumps(manifest, indent=2, sort_keys=True))


if __name__ == '__main__':
    main()

"""Integration against ARM BusyBox under qemu-user, with a host fixture process."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
import unittest

REPO = Path(__file__).resolve().parents[2]
ROOTFS = Path('/opt/nxks2/rootfs-112')


@unittest.skipUnless(shutil.which('qemu-arm-static') and shutil.which('cc') and ROOTFS.exists(),
                     'requires qemu-arm-static, cc and NX500 rootfs')
class ArmBusyboxTest(unittest.TestCase):
    def test_lock_and_pidof_with_real_arm_busybox(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            prefix = root / 'sysroot'
            prefix.mkdir()
            # The extracted rootfs contains an empty /proc. A minimal loader
            # prefix leaves /proc unresolved so qemu-user uses the host procfs.
            for directory in ('lib', 'usr', 'etc'):
                (prefix / directory).symlink_to(ROOTFS / directory, target_is_directory=True)
            source = root / 'keyscan.c'
            source.write_text('#include <unistd.h>\nint main(void) { sleep(60); return 0; }\n')
            subprocess.run(['cc', str(source), '-o', str(root / 'keyscan')], check=True)
            busybox = root / 'busybox'
            busybox.write_text('#!/bin/sh\nexport LC_ALL=C\nexec qemu-arm-static -L '
                               + str(prefix) + ' ' + str(REPO / 'scripts/busybox') + ' "$@"\n')
            busybox.chmod(0o755)
            env = dict(os.environ, NXWA_KEYSCAN_ROOT=str(root), NXWA_KEYSCAN_LOCK=str(root / 'lock'))
            child = None
            try:
                first = subprocess.run(['sh', str(REPO / 'scripts/keyscan-start.sh')],
                                       env=env, text=True, capture_output=True, timeout=10)
                observed = subprocess.run([str(busybox), 'pidof', 'keyscan'], text=True, capture_output=True)
                matching = []
                for proc in Path('/proc').glob('[0-9]*/exe'):
                    try:
                        if os.readlink(proc) == str(root / 'keyscan'):
                            matching.append(proc.parent.name)
                    except OSError:
                        pass
                self.assertEqual(first.returncode, 0, first.stdout + first.stderr +
                                 f' pidof={observed.returncode}:{observed.stdout!r} matching={matching}')
                self.assertTrue(first.stdout.startswith('STARTED pid='), first.stdout)
                child = int(first.stdout.strip().split('=')[1])
                second = subprocess.run(['sh', str(REPO / 'scripts/keyscan-start.sh')],
                                        env=env, text=True, capture_output=True, timeout=10)
                self.assertEqual(second.returncode, 2, second.stdout + second.stderr)
                os.kill(child, 15)
                child = None
                # The supervisor must release the lock when its child exits.
                deadline = time.monotonic() + 5
                while True:
                    retry = subprocess.run(['sh', str(REPO / 'scripts/keyscan-start.sh')],
                                           env=env, text=True, capture_output=True, timeout=10)
                    if retry.returncode != 2 or time.monotonic() >= deadline:
                        break
                    time.sleep(0.1)
                self.assertEqual(retry.returncode, 0, retry.stdout + retry.stderr)
                self.assertTrue(retry.stdout.startswith('STARTED pid='), retry.stdout)
                child = int(retry.stdout.strip().split('=')[1])
            finally:
                if child:
                    try:
                        os.kill(child, 15)
                    except ProcessLookupError:
                        pass
                # A failed observation can still leave the fixture process alive.
                for proc in Path('/proc').glob('[0-9]*/exe'):
                    try:
                        if os.readlink(proc) == str(root / 'keyscan'):
                            os.kill(int(proc.parent.name), 15)
                    except (OSError, ValueError):
                        pass


if __name__ == '__main__':
    unittest.main()

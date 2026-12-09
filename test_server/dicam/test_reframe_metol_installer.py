#!/usr/bin/env python3
"""Isolated host-shell test of Metol installer paths using Reframe evidence.

Absolute device paths are redirected into a temporary fixture. Camera commands,
mount, onboard, and reboot are stubs. This does not emulate dfmsd or systemd.
"""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[2]
REFRAME_BT = Path('/mnt/e/NXWA/rea-tmp/reframe-bluetoothd.bin')


@unittest.skipUnless(REFRAME_BT.is_file(), 'requires extracted Reframe bluetoothd')
class InstallerTest(unittest.TestCase):
    def test_first_install_and_incremental_update(self):
        with tempfile.TemporaryDirectory(prefix='metol-reframe-install-') as tmp:
            root = Path(tmp)
            for d in ('mnt/mmc/scripts', 'usr/sbin', 'opt/usr/nx-ks', 'etc', 'bin', 'sdcard'):
                (root / d).mkdir(parents=True, exist_ok=True)
            (root / 'etc/version.info').write_text('1.12\nNX500\nNX500GLU0APC1\n')
            original = REFRAME_BT.read_bytes()
            (root / 'usr/sbin/bluetoothd').write_bytes(original)
            (root / 'usr/sbin/bluetoothd').chmod(0o755)
            for cmd in ('mount', 'sleep', 'sync', 'killall', 'reboot'):
                f = root / 'bin' / cmd
                f.write_text('#!/bin/sh\nexit 0\n')
                f.chmod(0o755)
            st = root / 'bin/st'
            st.write_text('#!/bin/sh\necho LCD\n')
            st.chmod(0o755)
            sd = root / 'mnt/mmc'
            (sd / 'scripts/payload-sync.sh').write_text((REPO / 'scripts/payload-sync.sh').read_text())
            for name in ('popup_timeout', 'onboard.sh'):
                f = sd / 'scripts' / name
                f.write_text('#!/bin/sh\nexit 0\n')
                f.chmod(0o755)
            (sd / 'scripts/init.sh').write_text('#!/bin/sh\nexit 0\n')
            (sd / 'scripts/init.sh').chmod(0o755)
            env = dict(os.environ, PATH=str(root / 'bin') + ':/usr/bin:/bin')
            source = (REPO / 'install.sh').read_text()
            for path in ('/mnt/mmc', '/usr/sbin', '/opt/usr', '/etc/version.info', '/sdcard'):
                source = source.replace(path, str(root) + path)
            source = source.replace('/tmp/nx-ks-gamma.log', str(root / 'gamma.log'))
            installer = root / 'install-test.sh'
            installer.write_text(source)
            for run in range(2):
                for name in ('info.tg', 'nx_cs.adj', 'install.sh'):
                    (sd / name).write_text('fixture')
                if run:
                    (sd / 'scripts/init.sh').write_text('#!/bin/sh\n# updated\n')
                result = subprocess.run(['bash', str(installer)], env=env, text=True,
                                        capture_output=True, timeout=15)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                hook = (root / 'usr/sbin/bluetoothd').read_text()
                self.assertIn(str(root / 'opt/usr/nx-ks/init.sh'), hook)
                self.assertEqual((root / 'usr/sbin/bluetoothd.orig').read_bytes(), original)
                self.assertFalse((sd / 'info.tg').exists())
            self.assertIn('updated', (root / 'opt/usr/nx-ks/init.sh').read_text())


if __name__ == '__main__':
    unittest.main()

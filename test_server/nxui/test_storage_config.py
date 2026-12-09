import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[2]


class StorageConfigTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.loader = REPO / 'scripts/storage-config.sh'
        self.ctl = REPO / 'scripts/storage-configctl.sh'
        bb = self.root / 'busybox'
        bb.write_text('#!/bin/sh\ncmd=$1; shift\n[ "$cmd" != sync ] || exit 0\nexec "$cmd" "$@"\n')
        bb.chmod(0o755)
        self.env = dict(os.environ, NXWA_STORAGE_ROOT=str(self.root), NXWA_DATA_ROOT=str(self.root / 'data'), NX_RAM=str(self.root / 'ram'))
        self.env.pop('LUT_STORAGE', None); self.env.pop('FILMLAB_STORAGE', None)

    def load(self, **env):
        script = 'D=$1; DATA=$NXWA_DATA_ROOT; . "$2" || exit 1; printf "%s|%s\\n" "${LUT_STORAGE:-sd}" "${FILMLAB_STORAGE:-sd}"'
        return subprocess.run(['sh', '-c', script, 'fixture', str(self.root), str(self.loader)],
                              text=True, capture_output=True, env=dict(self.env, **env))

    def set_config(self, lut, film):
        return subprocess.run(['sh', str(self.ctl), 'set', lut, film], text=True,
                              capture_output=True, env=self.env)

    def test_default_set_and_environment_override(self):
        self.assertEqual(self.load().stdout.strip(), 'sd|sd')
        self.assertEqual(self.set_config('internal', 'auto').returncode, 0)
        self.assertEqual(self.load().stdout.strip(), 'internal|auto')
        self.assertEqual(self.load(LUT_STORAGE='sd').stdout.strip(), 'sd|auto')
        self.assertEqual(self.set_config('sd', 'bad').returncode, 2)
        self.assertEqual(self.load().stdout.strip(), 'internal|auto')

    def test_invalid_or_duplicate_is_not_executed(self):
        data = self.root / 'data'; data.mkdir()
        conf = data / 'storage.conf'
        victim = self.root / 'executed'
        for text in ('LUT_STORAGE=sd\nLUT_STORAGE=internal\nFILMLAB_STORAGE=sd\n',
                     f'LUT_STORAGE=sd\nFILMLAB_STORAGE=$(touch {victim})\n',
                     'LUT_STORAGE=sd\n'):
            conf.write_text(text)
            self.assertNotEqual(self.load().returncode, 0)
            self.assertFalse(victim.exists())

    def test_symlink_target_is_rejected(self):
        data = self.root / 'data'; data.mkdir()
        victim = self.root / 'other'; victim.write_text('preserve')
        (data / 'storage.conf').symlink_to(victim)
        self.assertNotEqual(self.set_config('sd', 'sd').returncode, 0)
        self.assertNotEqual(self.load().returncode, 0)
        self.assertEqual(victim.read_text(), 'preserve')

    def test_active_lut_session_prevents_incompatible_config(self):
        self.assertEqual(self.set_config('sd', 'sd').returncode, 0)
        state = self.root / 'ram/lut'
        (state / 'backup-mode').write_text('sd\n')
        result = self.set_config('internal', 'internal')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('pinned', result.stderr)
        self.assertEqual(self.load().stdout.strip(), 'sd|sd')
        self.assertEqual(self.set_config('sd', 'internal').returncode, 0)

    @unittest.skipUnless(shutil.which('qemu-arm-static') and Path('/opt/nxks2/rootfs-112').exists(),
                         'requires qemu-user and NX500 rootfs')
    def test_arm_shell_and_busybox_configuration_write(self):
        bb = self.root / 'busybox'
        bb.write_text('#!/bin/sh\n[ "$1" != sync ] || exit 0\nexport LC_ALL=C\n'
                      'exec qemu-arm-static -L /opt/nxks2/rootfs-112 '
                      + str(REPO / 'scripts/busybox') + ' "$@"\n')
        result = subprocess.run(['qemu-arm-static', '-L', '/opt/nxks2/rootfs-112',
                                 '/opt/nxks2/rootfs-112/bin/bash', str(self.ctl),
                                 'set', 'internal', 'internal'], text=True, capture_output=True,
                                env=dict(self.env, LC_ALL='C'))
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.load().stdout.strip(), 'internal|internal')


if __name__ == '__main__':
    unittest.main()

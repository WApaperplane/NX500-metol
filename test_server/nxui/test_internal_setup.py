import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[2]
SCRIPTS = REPO / 'scripts'


class InternalSetupTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.mod = self.root / 'mod'; self.mod.mkdir()
        self.data = self.root / 'user-data'
        self.src = self.root / 'looks'; self.src.mkdir()
        (self.mod / 'filmlab').mkdir()
        (self.mod / 'filmlab/recipes.json').write_text('{"recipes":{}}\n')
        (self.src / 'look.bin').write_bytes(b'x' * 19712)
        for name in ('internal-setup.sh', 'filmlab-internal-init.sh', 'lut-internal-import.sh',
                     'storage-configctl.sh', 'storage-config.sh', 'filmlab.sh', 'lut.sh', 'nxui.sh'):
            shutil.copy(SCRIPTS / name, self.mod / name)
        (self.mod / 'lut').mkdir(); (self.mod / 'nxui').mkdir()
        writer = self.mod / 'lut/nx_regtabwrite.arm'
        writer.write_text('#!/bin/sh\n[ "$1" = backup-paths ] || exit 1\n'
                          'echo /opt/usr/nxwa-data/lut/backup/still6_orig.bin\n'
                          'echo /opt/usr/nxwa-data/lut/backup/bv12_orig.bin\n')
        writer.chmod(0o755)
        for filename in ('lut/nx_slotwrite.arm', 'nxui/nxui.arm'):
            stub = self.mod / filename; stub.write_text('#!/bin/sh\nexit 0\n'); stub.chmod(0o755)
        bb = self.mod / 'busybox'
        bb.write_text('#!/bin/sh\ncmd=$1; shift\n[ "$cmd" != sync ] || exit 0\nexec "$cmd" "$@"\n')
        bb.chmod(0o755)
        (self.root / 'version').write_text('NX500\n1.12\n')
        (self.root / 'mounts').write_text('/dev/root / ext4 rw 0 0\n/dev/sd /opt/storage/sdcard exfat rw 0 0\n')
        self.env = dict(os.environ, NXWA_STORAGE_ROOT=str(self.mod), NXWA_DATA_ROOT=str(self.data),
                        NXWA_LUT_SOURCE=str(self.src), NXWA_VERSION_FILE=str(self.root / 'version'),
                        FILMLAB_MOUNTS=str(self.root / 'mounts'), NX_RAM=str(self.root / 'ram'))

    def run_setup(self, action):
        return subprocess.run(['sh', str(self.mod / 'internal-setup.sh'), action],
                              env=self.env, capture_output=True, text=True, timeout=15)

    def test_read_only_check_and_idempotent_preparation(self):
        self.assertEqual(self.run_setup('check').returncode, 0)
        self.assertFalse(self.data.exists())
        result = self.run_setup('prepare')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.data / 'lut/looks/look.bin').read_bytes(), b'x' * 19712)
        self.assertEqual((self.data / 'storage.conf').read_text(),
                         'LUT_STORAGE=internal\nFILMLAB_STORAGE=internal\n')
        recipe = self.data / 'filmlab/recipes.json'; recipe.write_text('user edits')
        look = self.data / 'lut/looks/look.bin'; look.write_bytes(b'y' * 19712)
        result = self.run_setup('prepare')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(recipe.read_text(), 'user edits')
        self.assertEqual(look.read_bytes(), b'y' * 19712)

    def test_invalid_import_does_not_change_configuration(self):
        self.data.mkdir(); conf = self.data / 'storage.conf'; conf.write_text('previous')
        (self.src / 'look.bin').write_bytes(b'bad size')
        result = self.run_setup('prepare')
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(conf.read_text(), 'previous')

    def test_active_sd_session_refuses_switch(self):
        state = self.root / 'ram/lut'; state.mkdir(parents=True)
        (state / 'backup-mode').write_text('sd\n')
        result = self.run_setup('prepare')
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse((self.data / 'storage.conf').exists())
        self.assertTrue((self.data / 'lut/looks/look.bin').exists())

    def test_old_writer_refuses_before_preparing(self):
        (self.mod / 'lut/nx_regtabwrite.arm').write_text('#!/bin/sh\nexit 1\n')
        result = self.run_setup('prepare')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('lacks internal backup support', result.stdout)
        self.assertFalse(self.data.exists())

    def test_missing_mount_and_wrong_camera_are_rejected(self):
        (self.root / 'mounts').write_text('/dev/root / ext4 rw 0 0\n')
        self.assertNotEqual(self.run_setup('prepare').returncode, 0)
        self.assertFalse(self.data.exists())
        (self.root / 'mounts').write_text('/dev/sd /mnt/mmc exfat rw 0 0\n')
        (self.root / 'version').write_text('NX1\n')
        self.assertNotEqual(self.run_setup('prepare').returncode, 0)
        self.assertFalse(self.data.exists())
        (self.root / 'version').write_text('NX500\n1.13\n')
        self.assertNotEqual(self.run_setup('prepare').returncode, 0)
        self.assertFalse(self.data.exists())

    @unittest.skipUnless(shutil.which('qemu-arm-static') and Path('/opt/nxks2/rootfs-112').exists(),
                         'requires qemu-user and NX500 rootfs')
    def test_arm_shell_and_busybox_prepare(self):
        bb = self.mod / 'busybox'
        bb.write_text('#!/bin/sh\n[ "$1" != sync ] || exit 0\nexport LC_ALL=C\n'
                      'exec qemu-arm-static -L /opt/nxks2/rootfs-112 '
                      + str(SCRIPTS / 'busybox') + ' "$@"\n')
        result = subprocess.run(['qemu-arm-static', '-L', '/opt/nxks2/rootfs-112',
                                 '/opt/nxks2/rootfs-112/bin/bash', str(self.mod / 'internal-setup.sh'), 'prepare'],
                                env=dict(self.env, LC_ALL='C'), capture_output=True, text=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.data / 'lut/looks/look.bin').read_bytes(), b'x' * 19712)


if __name__ == '__main__':
    unittest.main()

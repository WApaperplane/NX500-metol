"""Exercise the ARM CLI without opening /dev/mem or writing camera state."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
QEMU = shutil.which('qemu-arm-static')
CC = shutil.which('arm-linux-gnueabi-gcc')


@unittest.skipUnless(QEMU and CC, 'requires ARM cross compiler and qemu-user')
class BackupPathsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.binary = Path(cls.tmp.name) / 'regtab.arm'
        subprocess.run([CC, '-O0', '-Wall', '-Wextra', '-Werror', '-nostdlib', '-static',
                        '-fno-builtin', '-fno-stack-protector', '-fno-pic', '-no-pie',
                        '-fomit-frame-pointer', '-marm', '-mfloat-abi=soft', '-Wl,-e,_start',
                        '-o', str(cls.binary), str(HERE / 'nx_regtabwrite.c')], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_tool(self, *args):
        return subprocess.run([QEMU, str(self.binary), *args], capture_output=True, text=True, timeout=5)

    def test_default_and_internal_paths(self):
        default = self.run_tool('backup-paths')
        internal = self.run_tool('backup-paths', '--internal')
        self.assertEqual(default.returncode, 0)
        self.assertEqual(internal.returncode, 0)
        self.assertEqual(default.stdout.splitlines()[1:], [
            '/mnt/mmc/nxwa_regtab_20261018/still6_orig.bin',
            '/mnt/mmc/nxwa_regtab_20261018/bv12_orig.bin'])
        self.assertEqual(internal.stdout.splitlines()[1:], [
            '/opt/usr/nxwa-data/lut/backup/still6_orig.bin',
            '/opt/usr/nxwa-data/lut/backup/bv12_orig.bin'])

    def test_packaged_binary_matches_rebuilt_source(self):
        self.assertEqual(self.binary.read_bytes(), (HERE.parents[1] / 'scripts/lut/nx_regtabwrite.arm').read_bytes())

    def test_invalid_options_are_rejected_before_memory_access(self):
        for args in (('backup-paths', '--bad'), ('status', '0x81119f00', '--internal'),
                     ('still-set', '0x81119f00', '--bad'),
                     ('bv-set', '0x81119f00', '--internal', 'extra')):
            with self.subTest(args=args):
                result = self.run_tool(*args)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('REFUSE: invalid backup option', result.stdout)
                self.assertNotIn('/dev/mem', result.stdout)

    @unittest.skipUnless(hasattr(os, 'geteuid') and os.geteuid() == 0 and shutil.which('chroot'),
                         'requires isolated chroot with root privileges')
    def test_set_and_restore_use_selected_backups(self):
        # All device paths are inside a temporary chroot: mem is an ordinary
        # sparse file, never the host or camera /dev/mem.
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / 'dev').mkdir()
            (root / 'opt/usr/nxwa-data/lut/backup').mkdir(parents=True)
            (root / 'mnt/mmc/nxwa_regtab_20261018').mkdir(parents=True)
            shutil.copy(QEMU, root / 'qemu-arm-static')
            shutil.copy(self.binary, root / 'writer')
            mem = root / 'dev/mem'
            with mem.open('wb') as f:
                f.truncate(0x80384000)
            offset = 0x80380000 + 0x2c5c
            original = b''.join((0x81000000 + n * 4096).to_bytes(4, 'little') for n in range(6))
            with mem.open('r+b') as f:
                f.seek(offset); f.write(original)
            def run(*args):
                return subprocess.run(['chroot', str(root), '/qemu-arm-static', '/writer', *args],
                                      text=True, capture_output=True, timeout=10)
            result = run('still-set', '0x81119f00', '--internal')
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            backup = root / 'opt/usr/nxwa-data/lut/backup/still6_orig.bin'
            self.assertEqual(backup.read_bytes(), original)
            self.assertFalse((root / 'mnt/mmc/nxwa_regtab_20261018/still6_orig.bin').exists())
            with mem.open('rb') as f:
                f.seek(offset); self.assertEqual(f.read(24), bytes.fromhex('009f1181') * 6)
            result = run('still-write', '0x8111ec00', '--internal')
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertEqual(backup.read_bytes(), original)
            with mem.open('rb') as f:
                f.seek(offset); self.assertEqual(f.read(24), bytes.fromhex('00ec1181') * 6)
            result = run('still-restore', '0x81119f00', '--internal')
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            with mem.open('rb') as f:
                f.seek(offset); self.assertEqual(f.read(24), original)
            # The other still branch and the original SD default both retain
            # their own backup and restore exactly their pre-write values.
            for mode, table_offset, count, selected, expected in (
                ('bv', 0x2b00, 12, ('--internal',), root / 'opt/usr/nxwa-data/lut/backup/bv12_orig.bin'),
                ('still', 0x2c5c, 6, (), root / 'mnt/mmc/nxwa_regtab_20261018/still6_orig.bin'),
                ('bv', 0x2b00, 12, (), root / 'mnt/mmc/nxwa_regtab_20261018/bv12_orig.bin'),
            ):
                with self.subTest(mode=mode, selected=selected):
                    pos = 0x80380000 + table_offset
                    data = b''.join((0x81000000 + n * 4096).to_bytes(4, 'little') for n in range(count))
                    with mem.open('r+b') as f:
                        f.seek(pos); f.write(data)
                    result = run(mode + '-set', '0x81119f00', *selected)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertEqual(expected.read_bytes(), data)
                    result = run(mode + '-restore', '0x81119f00', *selected)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    with mem.open('rb') as f:
                        f.seek(pos); self.assertEqual(f.read(count * 4), data)
            # A missing selected backup must fail before changing the table.
            backup.unlink()
            result = run('still-restore', '0x81119f00', '--internal')
            self.assertNotEqual(result.returncode, 0)
            with mem.open('rb') as f:
                f.seek(offset); self.assertEqual(f.read(24), original)
            # A failed initial backup must not update camera-memory fixture.
            (backup.parent / 'bv12_orig.bin').unlink()
            backup.parent.rmdir()
            result = run('still-set', '0x81119f00', '--internal')
            self.assertNotEqual(result.returncode, 0)
            with mem.open('rb') as f:
                f.seek(offset); self.assertEqual(f.read(24), original)


if __name__ == '__main__':
    unittest.main()

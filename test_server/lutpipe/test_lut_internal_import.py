import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[2] / 'scripts/lut-internal-import.sh'


class ImportTests(unittest.TestCase):
    def test_import_is_additive_and_includes_vlog(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            src = root / 'source'; src.mkdir()
            (src / 'fresh.bin').write_bytes(b'f' * 19712)
            (src / 'mine.bin').write_bytes(b'sd copy')
            (src / '_stock_A17.bin').write_bytes(b'not a look')
            (src / '_vlog').mkdir(); (src / '_vlog/log.bin').write_bytes(b'l' * 19712)
            internal = root / 'data/lut/looks'; internal.mkdir(parents=True)
            (internal / 'mine.bin').write_bytes(b'user edit')
            bb = root / 'busybox'; bb.write_text('#!/bin/sh\ncmd=$1; shift; exec "$cmd" "$@"\n'); bb.chmod(0o755)
            env = dict(os.environ, NXWA_LUT_ROOT=folder, NXWA_DATA_ROOT=str(root / 'data'), NXWA_LUT_SOURCE=str(src))
            def run():
                return subprocess.run(['sh', str(SCRIPT)], env=env, text=True, capture_output=True)
            first = run()
            self.assertEqual(first.returncode, 0, first.stdout + first.stderr)
            self.assertIn('added=2 kept=1 failed=0', first.stdout)
            self.assertEqual((internal / 'mine.bin').read_bytes(), b'user edit')
            self.assertEqual((internal / 'fresh.bin').read_bytes(), b'f' * 19712)
            self.assertEqual((internal / '_vlog/log.bin').read_bytes(), b'l' * 19712)
            self.assertFalse((internal / '_stock_A17.bin').exists())
            self.assertIn('added=0 kept=3 failed=0', run().stdout)

    def test_copy_corruption_is_not_published(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder); src = root / 'source'; src.mkdir()
            (src / 'fresh.bin').write_bytes(b'c' * 19712)
            bb = root / 'busybox'; bb.write_text('#!/bin/sh\ncmd=$1; shift; exec "$cmd" "$@"\n'); bb.chmod(0o755)
            cp = root / 'cp'; cp.write_text('#!/bin/sh\necho bad > "$2"\n'); cp.chmod(0o755)
            env = dict(os.environ, NXWA_LUT_ROOT=folder, NXWA_DATA_ROOT=str(root / 'data'), NXWA_LUT_SOURCE=str(src),
                       PATH=folder + ':' + os.environ['PATH'])
            result = subprocess.run(['sh', str(SCRIPT)], env=env, text=True, capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse((root / 'data/lut/looks/fresh.bin').exists())
            self.assertEqual(list((root / 'data/lut/looks').glob('*.import.*')), [])

    @unittest.skipUnless(shutil.which('qemu-arm-static') and Path('/opt/nxks2/rootfs-112').exists(),
                         'requires qemu-user and NX500 rootfs')
    def test_arm_busybox_import(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder); src = root / 'source'; src.mkdir()
            (src / 'look.bin').write_bytes(b'a' * 19712)
            bb = root / 'busybox'
            bb.write_text('#!/bin/sh\nexport LC_ALL=C\nexec qemu-arm-static -L '
                          '/opt/nxks2/rootfs-112 ' + str(SCRIPT.with_name('busybox')) + ' "$@"\n')
            bb.chmod(0o755)
            result = subprocess.run(['sh', str(SCRIPT)], text=True, capture_output=True,
                                    env=dict(os.environ, NXWA_LUT_ROOT=folder, NXWA_DATA_ROOT=str(root / 'data'), NXWA_LUT_SOURCE=str(src)))
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertEqual((root / 'data/lut/looks/look.bin').read_bytes(), b'a' * 19712)

    def test_invalid_binary_size_is_rejected(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder); src = root / 'source'; src.mkdir()
            (src / 'bad.bin').write_bytes(b'short')
            bb = root / 'busybox'; bb.write_text('#!/bin/sh\ncmd=$1; shift; exec "$cmd" "$@"\n'); bb.chmod(0o755)
            result = subprocess.run(['sh', str(SCRIPT)], text=True, capture_output=True,
                                    env=dict(os.environ, NXWA_LUT_ROOT=folder, NXWA_DATA_ROOT=str(root / 'data'), NXWA_LUT_SOURCE=str(src)))
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('invalid LUT size', result.stdout)
            self.assertFalse((root / 'data/lut/looks/bad.bin').exists())


if __name__ == '__main__':
    unittest.main()

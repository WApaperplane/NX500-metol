import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[2] / 'scripts/filmlab-internal-init.sh'
SELECTOR = SCRIPT.with_name('filmlab-select.sh')


class InternalLibraryTests(unittest.TestCase):
    def test_first_initialization_and_no_overwrite(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / 'filmlab').mkdir()
            seed = root / 'filmlab/recipes.json'
            seed.write_text('seed')
            busybox = root / 'busybox'
            busybox.write_text('#!/bin/sh\ncmd=$1; shift; exec "$cmd" "$@"\n')
            busybox.chmod(0o755)
            env = dict(os.environ, NXWA_FILMLAB_ROOT=folder, NXWA_DATA_ROOT=str(root / 'data'))
            def run():
                return subprocess.run(['sh', str(SCRIPT)], env=env, capture_output=True, text=True)
            self.assertIn('INITIALIZED', run().stdout)
            dest = root / 'data/filmlab/recipes.json'
            self.assertEqual(dest.read_text(), 'seed')
            dest.write_text('user changes')
            seed.write_text('new seed')
            self.assertIn('ALREADY_EXISTS', run().stdout)
            self.assertEqual(dest.read_text(), 'user changes')

    def test_missing_seed_is_rejected(self):
        with tempfile.TemporaryDirectory() as folder:
            result = subprocess.run(['sh', str(SCRIPT)],
                                    env=dict(os.environ, NXWA_FILMLAB_ROOT=folder, NXWA_DATA_ROOT=str(Path(folder) / 'data')),
                                    text=True, capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('missing seed', result.stdout)

    def test_successful_but_truncated_copy_is_rejected(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / 'filmlab').mkdir()
            (root / 'filmlab/recipes.json').write_text('complete seed')
            busybox = root / 'busybox'
            busybox.write_text('#!/bin/sh\ncmd=$1; shift; exec "$cmd" "$@"\n')
            busybox.chmod(0o755)
            fake = root / 'cp'
            fake.write_text('#!/bin/sh\nprintf partial > "$2"\n')
            fake.chmod(0o755)
            env = dict(os.environ, NXWA_FILMLAB_ROOT=folder, NXWA_DATA_ROOT=str(root / 'data'),
                       PATH=folder + ':' + os.environ['PATH'])
            result = subprocess.run(['sh', str(SCRIPT)], env=env, text=True, capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('copy mismatch', result.stdout)
            self.assertFalse((root / 'data/filmlab/recipes.json').exists())

    def test_concurrent_initializers_preserve_one_complete_copy(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / 'filmlab').mkdir()
            (root / 'filmlab/recipes.json').write_text('complete seed')
            busybox = root / 'busybox'
            busybox.write_text('#!/bin/sh\ncmd=$1; shift; exec "$cmd" "$@"\n')
            busybox.chmod(0o755)
            env = dict(os.environ, NXWA_FILMLAB_ROOT=folder, NXWA_DATA_ROOT=str(root / 'data'))
            commands = [subprocess.Popen(['sh', str(SCRIPT)], env=env,
                                         text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                        for _ in range(5)]
            outputs = [p.communicate(timeout=10) for p in commands]
            self.assertTrue(all(p.returncode == 0 for p in commands), outputs)
            self.assertEqual((root / 'data/filmlab/recipes.json').read_text(), 'complete seed')
            self.assertEqual(list((root / 'data/filmlab').glob('.recipes.*')), [])

    def test_existing_internal_library_needs_no_seed(self):
        with tempfile.TemporaryDirectory() as folder:
            dest = Path(folder) / 'data/filmlab/recipes.json'
            dest.parent.mkdir(parents=True)
            dest.write_text('user data')
            result = subprocess.run(['sh', str(SCRIPT)],
                                    env=dict(os.environ, NXWA_FILMLAB_ROOT=folder, NXWA_DATA_ROOT=str(Path(folder) / 'data')),
                                    text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('ALREADY_EXISTS', result.stdout)
            self.assertEqual(dest.read_text(), 'user data')

    def test_auto_select_mounted_card_or_internal_without_overwrite(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / 'filmlab').mkdir()
            (root / 'filmlab/recipes.json').write_text('seed')
            (root / 'filmlab-internal-init.sh').write_bytes(SCRIPT.read_bytes())
            busybox = root / 'busybox'
            busybox.write_text('#!/bin/sh\ncmd=$1; shift; exec "$cmd" "$@"\n')
            busybox.chmod(0o755)
            mounts = root / 'mounts'
            env = dict(os.environ, NXWA_FILMLAB_ROOT=folder, NXWA_DATA_ROOT=str(root / 'data'), FILMLAB_MOUNTS=str(mounts))
            def choose():
                return subprocess.run(['sh', str(SELECTOR)], env=env, text=True, capture_output=True)
            mounts.write_text('/dev/a / ext4 rw 0 0\n/dev/b /opt/storage/sdcard exfat rw 0 0\n')
            self.assertEqual(choose().stdout.strip(), '/mnt/mmc/filmlab')
            self.assertFalse((root / 'data/filmlab').exists())
            mounts.write_text('/dev/a / ext4 rw 0 0\n')
            self.assertEqual(choose().stdout.strip(), str(root / 'data/filmlab'))
            internal = root / 'data/filmlab/recipes.json'
            internal.write_text('user edits')
            self.assertEqual(choose().returncode, 0)
            self.assertEqual(internal.read_text(), 'user edits')
            mounts.unlink()
            self.assertNotEqual(choose().returncode, 0)
            mounts.write_text('')
            self.assertNotEqual(choose().returncode, 0)

    @unittest.skipUnless(shutil.which('qemu-arm-static') and Path('/opt/nxks2/rootfs-112').exists(),
                         'requires qemu-user and NX500 rootfs')
    def test_initialization_with_arm_busybox(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / 'filmlab').mkdir()
            (root / 'filmlab/recipes.json').write_text('seed')
            busybox = root / 'busybox'
            busybox.write_text('#!/bin/sh\nexport LC_ALL=C\nexec qemu-arm-static -L '
                               '/opt/nxks2/rootfs-112 ' + str(SCRIPT.with_name('busybox')) + ' "$@"\n')
            busybox.chmod(0o755)
            result = subprocess.run(['sh', str(SCRIPT)],
                                    env=dict(os.environ, NXWA_FILMLAB_ROOT=folder, NXWA_DATA_ROOT=str(root / 'data')),
                                    text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertEqual((root / 'data/filmlab/recipes.json').read_text(), 'seed')


if __name__ == '__main__':
    unittest.main()

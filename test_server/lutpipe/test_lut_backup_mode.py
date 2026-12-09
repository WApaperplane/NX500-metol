"""Exercise the actual shell's backup-mode guard with harmless IO doubles."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class LutBackupModeTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.mod = self.root / 'mod'
        (self.mod / 'lut').mkdir(parents=True)
        self.state = self.root / 'ram/lut'
        self.state.mkdir(parents=True)
        self.calls = self.root / 'calls'
        self.tool('busybox', 'cmd=$1; shift; exec "$cmd" "$@"')
        self.tool('lut/nx_slotwrite.arm', '''echo "SLOT $*" >> "$CALLS"
[ "$1" = read ] && { printf baseline > "$3"; echo 'SLOT dumped'; exit 0; }
echo 'READBACK ok'
''')
        self.tool('lut/nx_regtabwrite.arm', '''echo "REGT $*" >> "$CALLS"
if [ "$1" = backup-paths ]; then
  [ "${OLD_WRITER:-0}" = 0 ] || exit 1
  echo /opt/usr/nxwa-data/lut/backup/still6_orig.bin
  echo /opt/usr/nxwa-data/lut/backup/bv12_orig.bin
  exit 0
fi
echo 'READBACK ok'
''')
        shutil.copy(ROOT / 'scripts/nxstore.sh', self.mod / 'nxstore.sh')
        self.script = self.root / 'lut.sh'
        self.script.write_text((ROOT / 'scripts/lut.sh').read_text()
                               .replace('/opt/usr/nx-ks', str(self.mod))
                               .replace('/mnt/mmc', str(self.root / 'card')))
        # The wire protocol paths are intentionally camera-absolute, even in this fixture.
        self.internal = self.root / 'internal-backups'
        self.script.write_text(self.script.read_text().replace(
            'BAKDIR=/opt/usr/nxwa-data/lut/backup', 'BAKDIR=' + str(self.internal)))
        self.env = dict(os.environ, NX_RAM=str(self.root / 'ram'), NXWA_DATA_ROOT=str(self.mod / 'data'), NX_BB=str(self.mod / 'busybox'),
                        CALLS=str(self.calls), LUT_NOKICK='1')

    def tool(self, path, body):
        p = self.mod / path
        p.write_text('#!/bin/sh\n' + body + '\n')
        p.chmod(0o755)

    def run_lut(self, mode, backup='sd', **extra):
        return subprocess.run(['sh', str(self.script), mode], text=True, capture_output=True,
                              env=dict(self.env, LUT_BACKUP=backup, **extra), timeout=10)

    def test_video_pointer_restore_failure_keeps_recovery_state(self):
        self.assertEqual(self.run_lut('begin').returncode, 0)
        (self.state/'current').write_text('look')
        (self.state/'lutptr.bak').write_bytes(b'backup')
        self.tool('lut/nx_lutptr.arm', 'exit 1')
        result = self.run_lut('off')
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('video LUT pointer restore failed', result.stdout)
        self.assertTrue((self.state/'current').exists())
        self.assertTrue((self.state/'lutptr.bak').exists())

    def test_existing_sd_session_cannot_switch_to_internal(self):
        self.assertEqual(self.run_lut('begin').returncode, 0)
        self.assertEqual((self.state / 'backup-mode').read_text().strip(), 'sd')
        result = self.run_lut('off', 'internal')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('differs from active session', result.stdout)
        self.assertNotIn('view-restore', self.calls.read_text())

    def test_old_binary_rejected_before_memory_io(self):
        result = self.run_lut('begin', 'internal', OLD_WRITER='1')
        self.assertNotEqual(result.returncode, 0)
        self.assertNotIn('SLOT ', self.calls.read_text())
        self.assertFalse((self.state / 'ready').exists())

    def test_internal_session_refuses_sd_restore(self):
        self.assertEqual(self.run_lut('begin', 'internal').returncode, 0)
        self.assertEqual((self.state / 'backup-mode').read_text().strip(), 'internal')
        result = self.run_lut('off', 'sd')
        self.assertNotEqual(result.returncode, 0)
        self.assertNotIn('view-restore', self.calls.read_text())

    def test_unmarked_legacy_a18_backup_is_treated_as_sd(self):
        (self.state / 'a18_orig.bin').write_bytes(b'legacy')
        result = self.run_lut('off', 'internal')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('differs from active session', result.stdout)
        self.assertNotIn('view-restore', self.calls.read_text())

    def test_internal_restore_passes_mode_and_keeps_it_pinned(self):
        self.assertEqual(self.run_lut('begin', 'internal').returncode, 0)
        self.internal.mkdir()
        (self.internal / 'still6_orig.bin').write_bytes(b'fixture')
        (self.internal / 'bv12_orig.bin').write_bytes(b'fixture')
        result = self.run_lut('off', 'internal')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        calls = self.calls.read_text()
        self.assertIn('REGT still-restore 0x81119F00 --internal', calls)
        self.assertIn('REGT bv-restore 0x81119F00 --internal', calls)
        self.assertEqual((self.state / 'backup-mode').read_text().strip(), 'internal')
        self.assertNotEqual(self.run_lut('begin', 'sd').returncode, 0)

    def test_internal_apply_uses_internal_for_both_tables(self):
        looks = self.root / 'card/looks'
        looks.mkdir(parents=True)
        (looks / 'fixture.bin').write_bytes(bytes(19712))
        result = subprocess.run(['sh', str(self.script), 'apply', 'fixture'], text=True,
                                capture_output=True, env=dict(self.env, LUT_BACKUP='internal'), timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        calls = self.calls.read_text()
        self.assertIn('REGT still-set 0x81119F00 --internal', calls)
        self.assertIn('REGT bv-set 0x81119F00 --internal', calls)
        self.assertEqual((self.state / 'backup-mode').read_text().strip(), 'internal')

    def test_internal_library_uses_internal_backup_and_own_order(self):
        looks = self.mod / 'data/lut/looks'
        looks.mkdir(parents=True)
        (looks / 'internal.bin').write_bytes(bytes(19712))
        result = subprocess.run(['sh', str(self.script), 'apply', 'internal'], text=True,
                                capture_output=True, env=dict(self.env, LUT_STORAGE='internal'), timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('REGT still-set 0x81119F00 --internal', self.calls.read_text())
        self.assertEqual((self.state / 'backup-mode').read_text().strip(), 'internal')
        self.assertTrue((self.mod / 'data/lut/state').is_dir())
        self.assertFalse((self.root / 'card/lut/state').exists())

    def test_internal_library_rejects_sd_backup_override(self):
        result = subprocess.run(['sh', str(self.script), 'status'], text=True,
                                capture_output=True, env=dict(self.env, LUT_STORAGE='internal', LUT_BACKUP='sd'))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('requires internal backup', result.stderr)

    def test_persistent_config_selects_internal_backup(self):
        shutil.copy(ROOT / 'scripts/storage-config.sh', self.mod / 'storage-config.sh')
        (self.mod / 'data').mkdir()
        (self.mod / 'data/storage.conf').write_text('LUT_STORAGE=internal\nFILMLAB_STORAGE=internal\n')
        result = subprocess.run(['sh', str(self.script), 'begin'], text=True, capture_output=True,
                                env=self.env, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.state / 'backup-mode').read_text().strip(), 'internal')


if __name__ == '__main__':
    unittest.main()

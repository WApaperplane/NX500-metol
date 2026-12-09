import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).with_name('probe_boot_state.sh')


class BootStateProbeTest(unittest.TestCase):
    def test_process_count_units_and_missing_values(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            for pid, executable in ((12, '/usr/bin/di-camera-app'),
                                    (13, '/opt/usr/nx-ks/keyscan'),
                                    (14, '/opt/usr/nx-ks/keyscan')):
                proc = root / 'proc' / str(pid)
                proc.mkdir(parents=True)
                (proc / 'exe').symlink_to(executable)
                (proc / 'stat').write_text(f'{pid} (fixture) S\n')
            unit = root / 'usr/lib/systemd/system'
            unit.mkdir(parents=True)
            (unit / 'di-camera-app.service').write_text('ExecStart=disk-app\n')
            (root / 'proc' / '15').mkdir()
            fake = root / 'systemctl'
            fake.write_text('#!/bin/sh\nprintf "LoadState=loaded\\nNeedDaemonReload=yes\\n"\n')
            fake.chmod(0o755)
            env = dict(os.environ, NXWA_PROBE_ROOT=str(root), NXWA_PROBE_SYSTEMCTL=str(fake))
            report = subprocess.run(['sh', str(SCRIPT)], env=env, check=True,
                                    text=True, capture_output=True).stdout
            self.assertIn('app_count=1', report)
            self.assertIn('keyscan_count=2', report)
            self.assertEqual(report.count('unreadable_exe_count=1'), 2)
            self.assertIn('ExecStart=disk-app', report)
            self.assertIn('NeedDaemonReload=yes', report)
            self.assertIn('<unavailable>', report)
            self.assertEqual(report.count('collector_rc=0'), 3)

    def test_failed_systemctl_is_visible(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            fake = root / 'systemctl'
            fake.write_text('#!/bin/sh\nexit 7\n')
            fake.chmod(0o755)
            env = dict(os.environ, NXWA_PROBE_ROOT=temp, NXWA_PROBE_SYSTEMCTL=str(fake))
            report = subprocess.run(['sh', str(SCRIPT)], env=env, check=True,
                                    text=True, capture_output=True).stdout
            self.assertEqual(report.count('collector_rc=7'), 3)


if __name__ == '__main__':
    unittest.main()

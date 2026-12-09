import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[2] / 'scripts/keyscan-start.sh'


class KeyscanStartTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.pidfile = self.root / 'pid'
        self.countfile = self.root / 'starts'
        busybox = self.root / 'busybox'
        busybox.write_text('''#!/bin/sh
cmd=$1; shift
case "$cmd" in
flock) exec flock "$@" ;;
mktemp) exec mktemp "$@" ;;
pidof) [ -r "$TEST_PID" ] && kill -0 "$(cat "$TEST_PID")" 2>/dev/null && cat "$TEST_PID" ;;
esac
''')
        busybox.chmod(0o755)
        keyscan = self.root / 'keyscan'
        keyscan.write_text('''#!/bin/sh
echo "$$" > "$TEST_PID"
echo started >> "$TEST_COUNT"
exec sleep 30
''')
        keyscan.chmod(0o755)
        self.env = dict(os.environ, NXWA_KEYSCAN_ROOT=str(self.root),
                        NXWA_KEYSCAN_LOCK=str(self.root / 'lock'),
                        TEST_PID=str(self.pidfile), TEST_COUNT=str(self.countfile))

    def tearDown(self):
        if self.pidfile.exists():
            try:
                os.kill(int(self.pidfile.read_text()), 15)
            except ProcessLookupError:
                pass
        self.tmp.cleanup()

    def run_start(self):
        return subprocess.run(['sh', str(SCRIPT)], env=self.env, text=True,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=8)

    def test_repeated_calls_start_once(self):
        # Detach child stdout/stderr like a real service; otherwise the inherited
        # test pipe remains open while the long-lived keyscan process runs.
        with open(self.root / 'out', 'w+') as output:
            first = subprocess.run(['sh', str(SCRIPT)], env=self.env, text=True,
                                   stdout=output, stderr=output, timeout=8)
        self.assertEqual(first.returncode, 0)
        second = self.run_start()
        self.assertEqual(second.returncode, 2)
        self.assertIn('BUSY', second.stdout)
        self.assertEqual(self.countfile.read_text().splitlines(), ['started'])

    def test_failed_start_reports_failure(self):
        (self.root / 'keyscan').write_text('#!/bin/sh\nexit 1\n')
        result = self.run_start()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('did not become observable', result.stdout)

    def test_missing_executable(self):
        (self.root / 'keyscan').unlink()
        result = self.run_start()
        self.assertEqual(result.returncode, 1)
        self.assertIn('missing executable', result.stdout)

    def test_concurrent_starts_only_once(self):
        with open(self.root / 'out1', 'w+') as first_out, open(self.root / 'out2', 'w+') as second_out:
            first = subprocess.Popen(['sh', str(SCRIPT)], env=self.env, stdout=first_out, stderr=first_out)
            second = subprocess.Popen(['sh', str(SCRIPT)], env=self.env, stdout=second_out, stderr=second_out)
            codes = [first.wait(timeout=8), second.wait(timeout=8)]
        self.assertIn(0, codes)
        self.assertTrue(all(code in (0, 2) for code in codes))
        self.assertEqual(self.countfile.read_text().splitlines(), ['started'])

    def test_pidof_failure_does_not_start(self):
        busybox = self.root / 'busybox'
        busybox.write_text('#!/bin/sh\n[ "$1" = flock ] && { shift; exec flock "$@"; }\nexit 3\n')
        result = self.run_start()
        self.assertEqual(result.returncode, 1)
        self.assertIn('pidof unavailable', result.stdout)
        self.assertFalse(self.countfile.exists())

    def test_slow_start_retains_lock_after_timeout(self):
        (self.root / 'keyscan').write_text('#!/bin/sh\nsleep 5\necho "$$" > "$TEST_PID"\necho started >> "$TEST_COUNT"\nexec sleep 30\n')
        first = self.run_start()
        self.assertEqual(first.returncode, 1)
        second = self.run_start()
        self.assertEqual(second.returncode, 2)
        self.assertIn('BUSY', second.stdout)
        import time
        time.sleep(3)
        self.assertEqual(self.countfile.read_text().splitlines(), ['started'])


if __name__ == '__main__':
    unittest.main()

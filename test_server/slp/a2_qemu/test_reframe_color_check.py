#!/usr/bin/env python3
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[3] / 'scripts' / 'reframe-color-check.sh'


class ReframeCheck(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.library = self.root / 'lib.so'
        self.library.touch()
        self.busybox = self.root / 'busybox'
        self.busybox.write_text('#!/bin/sh\ncase "$2" in\n0x80051b14) echo "$SIG";;\n0x80051b10) echo "$STATE";;\n*) exit 1;;\nesac\n')
        self.busybox.chmod(0o755)
        self.addCleanup(self.temp.cleanup)

    def run_check(self, signature='0x43503150', state='0x00000000'):
        env = dict(os.environ, SIG=signature, STATE=state)
        return subprocess.run(['sh', str(SCRIPT), str(self.busybox), str(self.library)], env=env, capture_output=True)

    def test_off_is_allowed(self):
        self.assertEqual(self.run_check().returncode, 0)

    def test_on_and_unknown_are_rejected(self):
        for state in ('0x80B85000', '0x12345678', ''):
            self.assertNotEqual(self.run_check(state=state).returncode, 0)

    def test_unknown_firmware_is_rejected(self):
        self.assertNotEqual(self.run_check(signature='0x00000000').returncode, 0)

    def test_non_reframe_is_unchanged(self):
        self.library.unlink()
        self.assertEqual(self.run_check().returncode, 0)


if __name__ == '__main__':
    unittest.main()

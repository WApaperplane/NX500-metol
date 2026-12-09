#!/usr/bin/env python3
"""eyeaf-rescue.sh 的离线测试：不依赖 App、不依赖网络的自救路径。"""
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "scripts/eyeaf-rescue.sh"

UNIT_BODY = """[Unit]
Description=Samsung Camera App

[Service]
Type=simple
ExecStart=/usr/apps/com.samsung.di-camera-app/bin/di-camera-app --restore-mode=1
Restart=always
"""

BROKEN_BODY = """[Service]
ExecStart=/opt/usr/nx-ks/eyeaf/launch.sh --restore-mode=1
"""


class RescueTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        base = Path(self.tmp.name)
        self.state = base / "state"
        self.unit = base / "di-camera-app.service"
        self.state.mkdir()
        self.unit.write_text(BROKEN_BODY, encoding="utf-8")
        (self.state / "enabled").write_text("enabled\n", encoding="utf-8")
        self.env = dict(os.environ)
        self.env.update({
            "NX_EYEAF_STATE": str(self.state),
            "NX_EYEAF_UNIT": str(self.unit),
            "NX_EYEAF_BUSYBOX": "",
            "NX_EYEAF_NO_REMOUNT": "1",
            "NX_EYEAF_NO_RELOAD": "1",
        })
        self.env.pop("NX_EYEAF_UNIT_SOURCE", None)

    def tearDown(self):
        self.tmp.cleanup()

    def run_cmd(self, *args):
        return subprocess.run(["sh", str(SCRIPT), *args], env=self.env,
                              capture_output=True, text=True, timeout=30)

    def test_status_lists_candidate(self):
        (self.state / "unit.bak").write_text(UNIT_BODY, encoding="utf-8")
        r = self.run_cmd("status")
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertIn("CANDIDATE", r.stdout)
        self.assertIn("unit.bak", r.stdout)
        self.assertIn("ENABLED yes", r.stdout)

    def test_restore_prefers_same_partition_copy(self):
        (self.unit.parent / "x.service.eyeaf.bak").write_text("ignored\n", encoding="utf-8")
        sidecar = Path(str(self.unit) + ".eyeaf.bak")
        sidecar.write_text(UNIT_BODY, encoding="utf-8")
        (self.state / "unit.bak").write_text("[Service]\nExecStart=/dirty\n", encoding="utf-8")
        r = self.run_cmd("restore")
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertIn("EYEAF_RESCUE_OK", r.stdout)
        self.assertEqual(self.unit.read_text(encoding="utf-8"), UNIT_BODY)
        self.assertFalse((self.state / "enabled").exists())

    def test_restore_falls_back_to_state_backup(self):
        (self.state / "unit.bak").write_text(UNIT_BODY, encoding="utf-8")
        r = self.run_cmd("restore")
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertEqual(self.unit.read_text(encoding="utf-8"), UNIT_BODY)

    def test_candidate_with_launch_refused(self):
        (self.state / "unit.bak").write_text(BROKEN_BODY, encoding="utf-8")
        r = self.run_cmd("restore")
        self.assertEqual(r.returncode, 1)
        self.assertIn("NO_VALID_CANDIDATE", r.stdout)
        self.assertEqual(self.unit.read_text(encoding="utf-8"), BROKEN_BODY)

    def test_no_candidate(self):
        r = self.run_cmd("restore")
        self.assertEqual(r.returncode, 1)
        self.assertIn("NO_VALID_CANDIDATE", r.stdout)

    def test_explicit_source_honoured(self):
        good = Path(self.tmp.name) / "stock.service"
        good.write_text(UNIT_BODY, encoding="utf-8")
        self.env["NX_EYEAF_UNIT_SOURCE"] = str(good)
        r = self.run_cmd("restore")
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertEqual(self.unit.read_text(encoding="utf-8"), UNIT_BODY)
        self.assertIn("from=" + str(good), r.stdout)

    def test_invalid_command(self):
        r = self.run_cmd("nuke")
        self.assertEqual(r.returncode, 2)
        self.assertIn("INVALID_COMMAND", r.stdout)


if __name__ == "__main__":
    unittest.main()

"""Offline checks for the passive marker; no real boot hooks or camera access."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).with_name("boot_marker.sh")


class BootMarkerTest(unittest.TestCase):
    def test_marks_and_missing_inputs(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            proc = root / "proc"
            (proc / "sys/kernel/random").mkdir(parents=True)
            (proc / "sys/kernel/random/boot_id").write_text("abc-123\n")
            (proc / "uptime").write_text("12.25 3.00\n")
            log = root / "markers"
            env = dict(os.environ, NXWA_MARKER_PROC=str(proc), NXWA_MARKER_LOG=str(log))
            for phase in ("pre_app", "post_app", "resume"):
                subprocess.run(["sh", str(SCRIPT), phase], env=env, check=True)
            self.assertEqual(log.read_text().splitlines(), [
                f"NXWA_BOOT_MARKER_V1 phase={phase} boot_id=abc-123 uptime=12.25"
                for phase in ("pre_app", "post_app", "resume")
            ])
            (proc / "uptime").unlink()
            subprocess.run(["sh", str(SCRIPT), "resume"], env=env, check=True)
            self.assertIn("uptime=unavailable", log.read_text().splitlines()[-1])
            before = log.read_bytes()
            self.assertEqual(subprocess.run(["sh", str(SCRIPT), "invalid"], env=env,
                                            capture_output=True).returncode, 2)
            self.assertEqual(log.read_bytes(), before)
            env["NXWA_MARKER_LOG"] = str(root / "missing" / "log")
            self.assertEqual(subprocess.run(["sh", str(SCRIPT), "resume"], env=env,
                                            capture_output=True).returncode, 1)


if __name__ == "__main__":
    unittest.main()

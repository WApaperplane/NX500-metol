#!/usr/bin/env python3
"""eyeaf 救援包（recovery/）的结构与行为测试。

救援包是一张独立 SD 卡：插卡后 dfmsd 执行 /mnt/mmc/install.sh，脚本只恢复 unit。
不依赖 App、不依赖网络、不依赖 busybox。
"""
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
RECOVERY = ROOT / "recovery"
SCRIPT = RECOVERY / "install.sh"

UNIT_BODY = """[Unit]
Description=Samsung Camera App

[Service]
Type=simple
ExecStart=/usr/apps/com.samsung.di-camera-app/bin/di-camera-app
Restart=always
"""

BROKEN = """[Service]
ExecStart=/bin/sh /opt/usr/nx-ks/eyeaf/launch.sh
"""


class RecoveryPackTest(unittest.TestCase):
    def test_trigger_triplet(self):
        self.assertEqual((RECOVERY / "info.tg").read_text(encoding="utf-8").strip(),
                         "./nx_cs.adj")
        self.assertEqual((RECOVERY / "nx_cs.adj").read_text(encoding="utf-8").strip(),
                         "shell script /mnt/mmc/install.sh")
        self.assertTrue(SCRIPT.is_file())

    def test_no_main_install_logic(self):
        # 救援包不能顺手把主模块装一遍：它只该处理 unit
        body = SCRIPT.read_text(encoding="utf-8")
        self.assertNotIn("cp -ar /mnt/mmc/scripts", body)
        self.assertNotIn("bluetoothd", body)

    def test_no_crlf(self):
        for path in RECOVERY.iterdir():
            if path.is_file():
                self.assertNotIn(b"\r\n", path.read_bytes(), path.name)

    def test_env_overrides_for_offline_test(self):
        tmp = tempfile.TemporaryDirectory()
        base = Path(tmp.name)
        state = base / "state"
        unit = base / "di-camera-app.service"
        state.mkdir()
        unit.write_text(BROKEN, encoding="utf-8")
        (state / "enabled").write_text("on\n", encoding="utf-8")
        (state / "unit.bak").write_text(UNIT_BODY, encoding="utf-8")
        env = dict(os.environ, NX_EYEAF_STATE=str(state), NX_EYEAF_UNIT=str(unit),
                   NX_EYEAF_NO_REMOUNT="1", NX_EYEAF_POPUP="/nonexistent",
                   NX_EYEAF_NO_RELOAD="1")
        run = subprocess.run(["sh", str(SCRIPT)], env=env, capture_output=True,
                             text=True, timeout=30)
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertEqual(unit.read_text(encoding="utf-8"), UNIT_BODY)
        self.assertFalse((state / "enabled").exists())
        tmp.cleanup()

    def test_refuses_candidate_with_launcher(self):
        tmp = tempfile.TemporaryDirectory()
        base = Path(tmp.name)
        state = base / "state"
        unit = base / "di-camera-app.service"
        state.mkdir()
        unit.write_text(BROKEN, encoding="utf-8")
        (state / "unit.bak").write_text(BROKEN, encoding="utf-8")
        env = dict(os.environ, NX_EYEAF_STATE=str(state), NX_EYEAF_UNIT=str(unit),
                   NX_EYEAF_NO_REMOUNT="1", NX_EYEAF_POPUP="/nonexistent",
                   NX_EYEAF_NO_RELOAD="1")
        run = subprocess.run(["sh", str(SCRIPT)], env=env, capture_output=True,
                             text=True, timeout=30)
        self.assertEqual(run.returncode, 1)
        self.assertIn("NO_VALID_CANDIDATE", run.stdout)
        self.assertEqual(unit.read_text(encoding="utf-8"), BROKEN)
        tmp.cleanup()

    def test_prefers_same_partition_copy(self):
        tmp = tempfile.TemporaryDirectory()
        base = Path(tmp.name)
        unit = base / "di-camera-app.service"
        unit.write_text(BROKEN, encoding="utf-8")
        Path(str(unit) + ".eyeaf.bak").write_text(UNIT_BODY, encoding="utf-8")
        env = dict(os.environ, NX_EYEAF_STATE=str(base / "none"),
                   NX_EYEAF_UNIT=str(unit), NX_EYEAF_NO_REMOUNT="1",
                   NX_EYEAF_POPUP="/nonexistent", NX_EYEAF_NO_RELOAD="1")
        run = subprocess.run(["sh", str(SCRIPT)], env=env, capture_output=True,
                             text=True, timeout=30)
        self.assertEqual(run.returncode, 0, run.stdout)
        self.assertEqual(unit.read_text(encoding="utf-8"), UNIT_BODY)
        tmp.cleanup()


if __name__ == "__main__":
    unittest.main()

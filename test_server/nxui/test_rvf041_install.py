#!/usr/bin/env python3
"""nxwifi-rvf-install.sh 的离线测试。

在临时目录里构造假载荷（自算 manifest），验证：
源哈希闸、逐项写入、备份、回滚、清单缺行拒绝。
不执行相机二进制，不接触 /opt。
"""
import hashlib
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "scripts/nxwifi-rvf-install.sh"

MANIFEST_FILES = [
    "bin/nxl-wifi-radio",
    "bin/nxl-wifi-server",
    "process.sh",
    "wireless/cfg80211-cn-low5g.ko",
    "wireless/web/app.js",
    "wireless/web/extra.js",
    "wireless/web/index.html",
]
EXTRA_FILES = {
    "bin/nxl-fileops": b"opstool\n",
    "wifi.sh": b"#!/bin/sh\nexit 0\n",
}


def sha(data):
    return hashlib.sha256(data).hexdigest()


class InstallerTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        base = Path(self.tmp.name)
        self.src = base / "src"
        self.dst = base / "dst"
        self.env = dict(os.environ)
        self.env.update({
            "NX_RVF_SRC": str(self.src),
            "NX_RVF_DST": str(self.dst),
            "NX_RVF_BUSYBOX": "",   # 用 PATH 里的 sha256sum
        })
        self.write_payload()

    def tearDown(self):
        self.tmp.cleanup()

    def write_payload(self, manifest_files=None, extra_files=None):
        files = {p: ("%s\n" % p).encode() for p in (manifest_files or MANIFEST_FILES)}
        files.update(extra_files if extra_files is not None else EXTRA_FILES)
        for rel, data in files.items():
            path = self.src / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        lines = []
        for rel in MANIFEST_FILES:
            data = (self.src / rel).read_bytes()
            lines.append("%s %s" % (sha(data), rel))
        mf = self.src / "data" / "wifi.manifest"
        mf.parent.mkdir(parents=True, exist_ok=True)
        mf.write_text("\n".join(lines) + "\n", encoding="utf-8")

    def run_cmd(self, *args):
        return subprocess.run(["sh", str(SCRIPT), *args], env=self.env,
                              capture_output=True, text=True, timeout=30)

    def test_check_ok(self):
        r = self.run_cmd("check")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("RVF_SRC_OK", r.stdout)

    def test_install_writes_and_backs_up(self):
        self.dst.mkdir(parents=True)
        old = b"old-server"
        (self.dst / "bin").mkdir()
        (self.dst / "bin" / "nxl-wifi-server").write_bytes(old)
        r = self.run_cmd("install")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("RVF_INSTALL_OK", r.stdout)
        self.assertEqual((self.dst / "bin" / "nxl-wifi-server").read_bytes(),
                         (self.src / "bin" / "nxl-wifi-server").read_bytes())
        backup = self.dst / ".replaced" / "bin" / "nxl-wifi-server"
        self.assertTrue(backup.exists())
        self.assertEqual(backup.read_bytes(), old)
        self.assertTrue(os.access(self.dst / "bin" / "nxl-wifi-fileops", os.F_OK) is False)

    def test_install_sets_exec_bits(self):
        self.dst.mkdir(parents=True)
        self.assertEqual(self.run_cmd("install").returncode, 0)
        for rel in ("bin/nxl-wifi-server", "bin/nxl-wifi-radio", "bin/nxl-fileops", "wifi.sh"):
            self.assertTrue(os.access(self.dst / rel, os.X_OK), rel)

    def test_status_after_install(self):
        self.dst.mkdir(parents=True)
        self.assertEqual(self.run_cmd("install").returncode, 0)
        r = self.run_cmd("status")
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertIn("RVF_STATUS_OK", r.stdout)

    def test_status_detects_tamper(self):
        self.dst.mkdir(parents=True)
        self.assertEqual(self.run_cmd("install").returncode, 0)
        (self.dst / "wireless" / "web" / "app.js").write_bytes(b"tampered")
        r = self.run_cmd("status")
        self.assertEqual(r.returncode, 1)
        self.assertIn("mismatch wireless/web/app.js", r.stdout)

    def test_rollback_restores_old(self):
        self.dst.mkdir(parents=True)
        (self.dst / "bin").mkdir()
        (self.dst / "bin" / "nxl-wifi-radio").write_bytes(b"old-radio")
        self.assertEqual(self.run_cmd("install").returncode, 0)
        r = self.run_cmd("rollback")
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertIn("RVF_ROLLBACK_OK", r.stdout)
        self.assertEqual((self.dst / "bin" / "nxl-wifi-radio").read_bytes(), b"old-radio")

    def test_rollback_without_backup_fails(self):
        self.dst.mkdir(parents=True)
        r = self.run_cmd("rollback")
        self.assertEqual(r.returncode, 1)
        self.assertIn("RVF_NO_BACKUP", r.stdout)

    def test_rollback_removes_files_absent_before_install(self):
        # 安装时原本不存在的文件（网页、fileops、manifest…）回滚必须删掉，
        # 否则留下"旧 bin + 新网页"的半套状态。
        self.dst.mkdir(parents=True)
        (self.dst / "bin").mkdir()
        (self.dst / "bin" / "nxl-wifi-server").write_bytes(b"old")
        self.assertEqual(self.run_cmd("install").returncode, 0)
        self.assertTrue((self.dst / "wireless" / "web" / "app.js").exists())
        self.assertEqual(self.run_cmd("rollback").returncode, 0)
        self.assertEqual((self.dst / "bin" / "nxl-wifi-server").read_bytes(), b"old")
        self.assertFalse((self.dst / "wireless" / "web" / "app.js").exists())
        self.assertFalse((self.dst / "bin" / "nxl-wifi-fileops").exists())

    def test_rollback_restores_every_overwritten_file(self):
        self.dst.mkdir(parents=True)
        for rel in ("process.sh", "wifi.sh", "data/wifi.manifest"):
            path = self.dst / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(("old:" + rel).encode())
        self.assertEqual(self.run_cmd("install").returncode, 0)
        self.assertEqual(self.run_cmd("rollback").returncode, 0)
        for rel in ("process.sh", "wifi.sh", "data/wifi.manifest"):
            self.assertEqual((self.dst / rel).read_bytes(), ("old:" + rel).encode(), rel)

    def test_source_hash_mismatch_rejected(self):
        (self.src / "bin" / "nxl-wifi-server").write_bytes(b"changed after manifest\n")
        r = self.run_cmd("check")
        self.assertEqual(r.returncode, 1)
        self.assertIn("RVF_SRC_HASH_MISMATCH:bin/nxl-wifi-server", r.stdout)

    def test_manifest_short_rejected(self):
        mf = self.src / "data" / "wifi.manifest"
        mf.write_text("".join(mf.read_text().splitlines(True)[:5]), encoding="utf-8")
        r = self.run_cmd("check")
        self.assertEqual(r.returncode, 1)
        self.assertIn("RVF_MANIFEST_INCOMPLETE", r.stdout)

    def test_missing_runtime_file_rejected(self):
        (self.src / "wifi.sh").unlink()
        r = self.run_cmd("check")
        self.assertEqual(r.returncode, 1)
        self.assertIn("RVF_SRC_INCOMPLETE:wifi.sh", r.stdout)

    def test_empty_manifest_rejected(self):
        mf = self.src / "data" / "wifi.manifest"
        mf.write_text("", encoding="utf-8")
        r = self.run_cmd("check")
        self.assertEqual(r.returncode, 1)
        self.assertIn("RVF_MANIFEST_INCOMPLETE:0", r.stdout)

    def test_invalid_command(self):
        r = self.run_cmd("nope")
        self.assertEqual(r.returncode, 2)
        self.assertIn("RVF_INVALID_COMMAND", r.stdout)


if __name__ == "__main__":
    unittest.main()

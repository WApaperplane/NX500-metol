#!/usr/bin/env python3
"""F1 形态 portrait6 部署包的结构与语义检查。

pin 住 `metol-extensions/portrait6/deploy/`：清单一致、启动器判据是 enabled
而不是 armed、verifier 的默认前缀与 manifest 一致。不执行相机程序。
"""
import hashlib
import json
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEPLOY = ROOT / "metol-extensions/portrait6/deploy"
EXPECTED_LIB = "105e71cb2247705be2f833890c335f83a85856499bb48dcf29f655b37188e1c4"


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


class Portrait6DeployTest(unittest.TestCase):
    def setUp(self):
        self.manifest = json.loads((DEPLOY / "manifest.json").read_text(encoding="utf-8"))

    def test_profile_and_launcher(self):
        self.assertEqual(self.manifest["profile"], "portrait6")
        self.assertEqual(self.manifest["launcher"], "f1")
        self.assertEqual(self.manifest["target_root"], "/opt/usr/nx-ks/eyeaf")
        self.assertFalse(self.manifest["camera_install_requested"])

    def test_library_pinned(self):
        self.assertEqual(digest(DEPLOY / "nxl-eye-af.so"), EXPECTED_LIB)

    def test_manifest_hashes_match_files(self):
        for entry in self.manifest["files"]:
            path = DEPLOY / entry["path"]
            self.assertTrue(path.is_file(), entry["path"])
            self.assertFalse(path.is_symlink(), entry["path"])
            self.assertEqual(digest(path), entry["sha256"], entry["path"])

    def test_launcher_gates_on_enabled_not_armed(self):
        body = (DEPLOY / "launch.sh").read_text(encoding="utf-8")
        # 注释里可以解释旧机制，判据只看非注释行
        code = "\n".join(line for line in body.splitlines()
                         if not line.strip().startswith("#"))
        self.assertIn("$state/enabled", code)
        self.assertNotIn("$state/armed", code)
        # F1 包不携带休眠链组件：少一个能被误启用的入口
        for name in ("wake.sh", "nx-eye-resume.service", "claim.arm"):
            self.assertFalse((DEPLOY / name).exists(), name)
        self.assertIn("55dcc781", code)
        self.assertIn("ec395123", code)
        self.assertIn("verify-payload.sh", code)

    def test_launcher_execs_app_on_fallback(self):
        body = (DEPLOY / "launch.sh").read_text(encoding="utf-8")
        self.assertIn('exec "$app" "$@"', body)

    def test_verifier_default_prefix(self):
        body = (DEPLOY / "verify-payload.sh").read_text(encoding="utf-8")
        self.assertIn("base=${1:-/opt/usr/nx-ks/eyeaf}", body)
        self.assertEqual(digest(DEPLOY / "verify-payload.sh"),
                         self.manifest["verifier_sha256"])

    def test_no_crlf_in_scripts(self):
        for path in DEPLOY.iterdir():
            if path.suffix in (".sh", ".service", ".md", ".json"):
                self.assertNotIn(b"\r\n", path.read_bytes(), path.name)

    def test_verifier_passes_on_payload(self):
        run = subprocess.run(["sh", str(DEPLOY / "verify-payload.sh"), str(DEPLOY)],
                             capture_output=True, text=True, timeout=60)
        if run.returncode != 0 and "sha256sum" in run.stderr:
            self.skipTest("sha256sum unavailable on host")
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)


if __name__ == "__main__":
    unittest.main()

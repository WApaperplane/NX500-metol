#!/usr/bin/env python3
"""安装链投递检查：SD 上的扩展载荷必须真的被复制到 /opt/usr/nx-ks。

两个新安装器默认从 /opt/usr/nx-ks/metol-extensions 取载荷，而主 install.sh
原来只同步 scripts/。少了这一段，装完包再跑 check 会报 PAYLOAD_INVALID。
"""
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
INSTALL = ROOT / "install.sh"


class InstallDispatchTest(unittest.TestCase):
    def setUp(self):
        self.body = INSTALL.read_text(encoding="utf-8")

    def test_metol_extensions_copied(self):
        self.assertIn("/mnt/mmc/metol-extensions", self.body)
        self.assertIn("/opt/usr/nx-ks/metol-extensions", self.body)

    def test_both_install_and_incremental_paths(self):
        # 首次全量装机与日常增量同步都要带扩展载荷
        self.assertEqual(self.body.count("sync_payload /mnt/mmc/metol-extensions"), 2,
                         "全量与增量两个分支都要投递")

    def test_dispatch_is_guarded(self):
        # 没有扩展目录的旧包不该因此安装失败
        self.assertIn('[ -d /mnt/mmc/metol-extensions ]', self.body)

    def test_eyeaf_rescue_present_on_device_path(self):
        # 救援脚本要随 scripts/ 同步到 /opt/usr/nx-ks/，否则 SSH 端无脚本可跑
        self.assertTrue((ROOT / "scripts/eyeaf-rescue.sh").is_file())


if __name__ == "__main__":
    unittest.main()

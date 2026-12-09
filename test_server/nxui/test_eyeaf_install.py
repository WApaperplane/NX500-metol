#!/usr/bin/env python3
"""eyeaf-install.sh 的离线测试。

用临时目录冒充 p14 状态目录、payload 与 systemd unit，不触碰 /opt 或机身。
覆盖：单元改写保留参数、幂等备份、开关、回滚、指纹闸、载荷篡改拒绝。
"""
import hashlib
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "scripts/eyeaf-install.sh"

UNIT_BODY = """[Unit]
Description=Samsung Camera App

[Service]
Type=simple
ExecStart=/usr/apps/com.samsung.di-camera-app/bin/di-camera-app --restore-mode=1
Restart=always

[Install]
WantedBy=multi-user.target
"""

VERIFY = """#!/bin/sh
set -eu
base=${1:-.}
actual=$(sha256sum "$base/nxl-eye-af.so" | cut -d' ' -f1)
[ "$actual" = "%s" ] || exit 1
"""


def digest(data):
    return hashlib.sha256(data).hexdigest()


class EyeAfInstallTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        base = Path(self.tmp.name)
        self.payload = base / "payload"
        self.state = base / "state"
        self.unit = base / "di-camera-app.service"
        self.app = base / "di-camera-app"
        self.payload.mkdir()
        lib = b"fake-eye-library-bytes"
        (self.payload / "nxl-eye-af.so").write_bytes(lib)
        (self.payload / "launch.sh").write_text("#!/bin/sh\nexec \"$@\"\n", encoding="utf-8")
        (self.payload / "wake.sh").write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
        (self.payload / "nx-eye-resume.service").write_text(
            "[Service]\nExecStart=/bin/sh wake.sh\n", encoding="utf-8")
        (self.payload / "claim.arm").write_bytes(b"arm-stub")
        (self.payload / "manifest.json").write_text("{}\n", encoding="utf-8")
        (self.payload / "verify-payload.sh").write_text(VERIFY % digest(lib), encoding="utf-8")
        self.unit.write_text(UNIT_BODY, encoding="utf-8")
        self.app.write_bytes(b"fake-app")
        self.env = dict(os.environ)
        self.env.update({
            "NX_EYEAF_PAYLOAD": str(self.payload),
            "NX_EYEAF_STATE": str(self.state),
            "NX_EYEAF_UNIT": str(self.unit),
            "NX_EYEAF_APP": str(self.app),
            "NX_EYEAF_APP_PINS": digest(b"fake-app"),
            "NX_EYEAF_BUSYBOX": "",
            "NX_EYEAF_NO_REMOUNT": "1",
            "NX_EYEAF_NO_RELOAD": "1",
            "NX_EYEAF_ALLOW_NO_SSH": "1",
        })

    def tearDown(self):
        self.tmp.cleanup()

    def run_cmd(self, *args):
        return subprocess.run(["sh", str(SCRIPT), *args], env=self.env,
                              capture_output=True, text=True, timeout=30)

    def test_check_reports_unit(self):
        r = self.run_cmd("check")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("PAYLOAD ok", r.stdout)
        self.assertIn("APP pin ok", r.stdout)
        self.assertIn("ExecStart=", r.stdout)

    def test_install_patches_unit_and_enables(self):
        r = self.run_cmd("install")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        body = self.unit.read_text(encoding="utf-8")
        self.assertIn("ExecStart=/bin/sh %s/launch.sh --restore-mode=1" % self.state, body)
        self.assertEqual(body.count("ExecStart="), 1)
        self.assertTrue((self.state / "enabled").exists())
        self.assertTrue((self.state / "nxl-eye-af.so").exists())
        self.assertTrue((self.state / "unit.bak").exists())
        self.assertEqual((self.state / "unit.bak").read_text(encoding="utf-8"), UNIT_BODY)

    def test_install_drops_sleep_chain_components(self):
        """旧包的休眠链入口即使躺在 payload 里，也不能落进 state。

        nx-on-wake 那条链（wake.sh / nx-eye-resume.service / claim.arm）在
        10-16 上把机身搞成软砖；F1 不需要其中任何一个，留着只会给以后误
        enable 留入口。
        """
        self.assertEqual(self.run_cmd("install").returncode, 0)
        for name in ("wake.sh", "nx-eye-resume.service", "claim.arm"):
            self.assertFalse((self.state / name).exists(), name)
        self.assertTrue((self.state / "launch.sh").exists())

    def test_install_is_idempotent_for_backup(self):
        self.assertEqual(self.run_cmd("install").returncode, 0)
        first = (self.state / "unit.bak").read_bytes()
        self.assertEqual(self.run_cmd("install").returncode, 0)
        self.assertEqual((self.state / "unit.bak").read_bytes(), first)
        self.assertEqual(self.unit.read_text(encoding="utf-8").count("launch.sh"), 1)

    def test_disable_then_enable(self):
        self.assertEqual(self.run_cmd("install").returncode, 0)
        self.assertEqual(self.run_cmd("disable").returncode, 0)
        self.assertFalse((self.state / "enabled").exists())
        r = self.run_cmd("status")
        self.assertIn("ENABLED no", r.stdout)
        self.assertEqual(self.run_cmd("enable").returncode, 0)
        self.assertTrue((self.state / "enabled").exists())

    def test_rollback_restores_unit(self):
        self.assertEqual(self.run_cmd("install").returncode, 0)
        r = self.run_cmd("rollback")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(self.unit.read_text(encoding="utf-8"), UNIT_BODY)
        self.assertFalse((self.state / "enabled").exists())

    def test_wrong_app_pin_refused(self):
        self.env["NX_EYEAF_APP_PINS"] = digest(b"another-app")
        r = self.run_cmd("install")
        self.assertEqual(r.returncode, 1)
        self.assertIn("APP_NOT_PINNED", r.stdout)
        self.assertEqual(self.unit.read_text(encoding="utf-8"), UNIT_BODY)

    def test_tampered_payload_refused(self):
        (self.payload / "nxl-eye-af.so").write_bytes(b"tampered")
        r = self.run_cmd("install")
        self.assertEqual(r.returncode, 1)
        self.assertIn("PAYLOAD_INVALID", r.stdout)
        self.assertEqual(self.unit.read_text(encoding="utf-8"), UNIT_BODY)

    def test_missing_launcher_in_payload_refused(self):
        (self.payload / "launch.sh").unlink()
        r = self.run_cmd("install")
        self.assertEqual(r.returncode, 1)
        self.assertIn("PAYLOAD_INVALID", r.stdout)

    def test_broken_launcher_syntax_refused(self):
        # 启动器语法坏 => unit 一旦指过去，冷启动就黑屏；安装必须在这里停住
        (self.payload / "launch.sh").write_text(
            "#!/bin/sh\nif then fi\n", encoding="utf-8")
        lib = (self.payload / "nxl-eye-af.so").read_bytes()
        (self.payload / "verify-payload.sh").write_text(
            VERIFY % digest(lib), encoding="utf-8")
        r = self.run_cmd("install")
        self.assertEqual(r.returncode, 1, r.stdout)
        self.assertIn("LAUNCHER_SYNTAX", r.stdout)
        self.assertEqual(self.unit.read_text(encoding="utf-8"), UNIT_BODY)

    def test_unit_without_execstart_refused(self):
        self.unit.write_text("[Service]\nType=simple\n", encoding="utf-8")
        r = self.run_cmd("install")
        self.assertEqual(r.returncode, 1)
        self.assertIn("UNIT_PATCH_FAILED", r.stdout)

    def test_unit_pointing_elsewhere_refused(self):
        # 指向 c2 补丁体/包装脚本的 unit：换 ExecStart 会让实际目标漂移
        body = UNIT_BODY.replace(
            "ExecStart=/usr/apps/com.samsung.di-camera-app/bin/di-camera-app",
            "ExecStart=/opt/usr/nx-ks/dicam/launch-wrapper.sh")
        self.unit.write_text(body, encoding="utf-8")
        r = self.run_cmd("install")
        self.assertEqual(r.returncode, 1)
        self.assertIn("UNIT_PATCH_FAILED", r.stdout)
        self.assertEqual(self.unit.read_text(encoding="utf-8"), body)

    def test_status_before_install(self):
        r = self.run_cmd("status")
        self.assertEqual(r.returncode, 1)
        self.assertIn("STATE_MISSING", r.stdout)

    def test_install_refuses_without_remote_rescue_path(self):
        self.env.pop("NX_EYEAF_ALLOW_NO_SSH", None)
        r = self.run_cmd("install")
        self.assertEqual(r.returncode, 1, r.stdout)
        self.assertIn("NO_REMOTE_RESCUE_PATH", r.stdout)
        self.assertEqual(self.unit.read_text(encoding="utf-8"), UNIT_BODY)

    def test_readback_failure_rolls_back(self):
        # 假 systemctl：磁盘内容已改，但 PID 1 解析出的仍是旧 ExecStart
        bindir = Path(self.tmp.name) / "bin"
        bindir.mkdir()
        fake = bindir / "systemctl"
        fake.write_text(
            "#!/bin/sh\n"
            'if [ "$1" = show ]; then\n'
            '  echo "ExecStart={ path=/usr/apps/com.samsung.di-camera-app/bin/di-camera-app }"\n'
            "fi\n"
            "exit 0\n", encoding="utf-8")
        fake.chmod(0o755)
        self.env["PATH"] = str(bindir) + os.pathsep + self.env["PATH"]
        self.env["NX_EYEAF_NO_RELOAD"] = "0"
        r = self.run_cmd("install")
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn("UNIT_PATCH_FAILED", r.stdout)
        self.assertEqual(self.unit.read_text(encoding="utf-8"), UNIT_BODY)

    def _stub(self, name, body):
        bindir = Path(self.tmp.name) / "bin"
        bindir.mkdir(exist_ok=True)
        path = bindir / name
        path.write_text(body, encoding="utf-8")
        path.chmod(0o755)
        self.env["PATH"] = str(bindir) + os.pathsep + os.environ["PATH"]

    def test_backup_created_only_after_remount_rw(self):
        # rootfs 只读：往 unit 同目录写 .eyeaf.bak 必须在 remount rw 之后。
        # 假 mount 在"开 rw"那一刻检查备份是否已存在——存在就说明顺序反了。
        order = Path(self.tmp.name) / "order.log"
        self._stub("mount", (
            "#!/bin/sh\n"
            f'echo "$@" >> "{order}"\n'
            'case "$*" in\n'
            f'  *remount,rw*) [ -f "{self.unit}.eyeaf.bak" ] && echo BAD_ORDER >> "{order}" ;;\n'
            "esac\n"
            "exit 0\n"))
        self.env["NX_EYEAF_NO_REMOUNT"] = "0"
        r = self.run_cmd("install")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        log = order.read_text(encoding="utf-8")
        self.assertIn("remount,rw", log)
        self.assertNotIn("BAD_ORDER", log)
        self.assertIn("remount,ro", log, "rw 窗口必须关回去")

    def test_daemon_reload_before_systemctl_show(self):
        # PID 1 不会因为磁盘变了就重读 unit：先 show 后 reload 会把正常安装判失败。
        flag = Path(self.tmp.name) / "reloaded"
        self._stub("systemctl", (
            "#!/bin/sh\n"
            f'if [ "$1" = daemon-reload ]; then : > "{flag}"; exit 0; fi\n'
            'if [ "$1" = show ]; then\n'
            f'  if [ -f "{flag}" ]; then echo "ExecStart={{ path=/bin/sh ; argv[]=/bin/sh {self.state}/launch.sh }}";\n'
            '  else echo "ExecStart={ path=/usr/apps/com.samsung.di-camera-app/bin/di-camera-app }"; fi\n'
            "fi\n"
            "exit 0\n"))
        self.env["NX_EYEAF_NO_RELOAD"] = "0"
        r = self.run_cmd("install")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertTrue(flag.exists(), "daemon-reload 必须先执行")
        self.assertIn("/bin/sh %s/launch.sh" % self.state,
                      self.unit.read_text(encoding="utf-8"))

    def test_invalid_command(self):
        r = self.run_cmd("bogus")
        self.assertEqual(r.returncode, 2)
        self.assertIn("INVALID_COMMAND", r.stdout)


if __name__ == "__main__":
    unittest.main()

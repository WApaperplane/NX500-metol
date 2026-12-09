#!/usr/bin/env python3
"""nxwifi-rvf.sh 的离线契约测试。

用临时目录里的假载荷代替 rvf041，不执行相机二进制、不访问设备。
覆盖：脱敏白名单、窗口参数校验、旧热点冲突、停会话回读、锁占用。
"""
import os
import shutil
import signal
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "scripts/nxwifi-rvf.sh"

FAKE = r"""#!/bin/sh
case "$1" in
 rvf-status)
   printf 'running=%s\nconnected=1\nap_state=%s\nip=192.168.1.5\nurl=http://192.168.1.5/\nssid_hex=4e58\npassword_hex=deadbeefcafe\nmode=hotspot\nreason=OK\nend=1\n' \
     "${FAKE_RUNNING:-1}" "${FAKE_AP:-0}"
   ;;
 rvf)
   printf 'window=%s\nrunning=1\nip=10.0.0.2\npassword_hex=secret123\nssid_hex=4142\nend=1\n' "$2"
   ;;
 rvf-stop)
   printf 'ap_state=%s\nrunning=0\npassword_hex=secret123\nend=1\n' "${FAKE_STOP_AP:-0}"
   ;;
 *) echo "unexpected $1" >&2; exit 2 ;;
esac
"""


class RvfEntryTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name) / "rvf041"
        (self.root / "bin").mkdir(parents=True)
        (self.root / "wireless" / "web").mkdir(parents=True)
        wifi = self.root / "wifi.sh"
        wifi.write_text(FAKE, encoding="utf-8")
        wifi.chmod(0o755)
        server = self.root / "bin" / "nxl-wifi-server"
        server.write_bytes(b"stub")
        server.chmod(0o755)
        self.lock = Path(self.tmp.name) / "run" / "rvf-cmd.lock"
        self.owner = Path(self.tmp.name) / "run" / "wifi-hotspot.owner"
        self.env = dict(os.environ)
        self.env.update({
            "NX_RVF_ROOT": str(self.root),
            "NX_RVF_LOCK": str(self.lock),
            "NX_RVF_HOT_OWNER": str(self.owner),
            "NX_RVF_BUSYBOX": "",          # 迫使用 PATH 里的 flock
        })

    def tearDown(self):
        self.tmp.cleanup()

    def run_cmd(self, *args, **env_extra):
        env = dict(self.env)
        env.update(env_extra)
        return subprocess.run(["sh", str(SCRIPT), *args], env=env,
                              capture_output=True, text=True, timeout=20)

    def assert_no_credentials(self, text):
        lowered = text.lower()
        self.assertNotIn("password_hex", lowered)
        self.assertNotIn("ssid_hex", lowered)
        self.assertNotIn("deadbeef", lowered)
        self.assertNotIn("secret123", lowered)

    def test_status_scrubs_credentials(self):
        r = self.run_cmd("status")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("running=1", r.stdout)
        self.assertIn("ip=192.168.1.5", r.stdout)
        self.assert_no_credentials(r.stdout)

    def test_start_requires_numeric_window(self):
        for win in ("", "abc", "-1", "0x1f"):
            r = self.run_cmd("start", win)
            self.assertEqual(r.returncode, 1, win)
            self.assertIn("RVF_WINDOW_UNAVAILABLE", r.stdout)

    def test_start_passes_window_and_scrubs(self):
        r = self.run_cmd("start", "73400321")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("running=1", r.stdout)
        self.assert_no_credentials(r.stdout)

    def test_conflict_with_live_hotspot_owner(self):
        self.owner.parent.mkdir(parents=True, exist_ok=True)
        self.owner.write_text(str(os.getpid()), encoding="utf-8")
        r = self.run_cmd("start", "73400321")
        self.assertEqual(r.returncode, 3, r.stdout)
        self.assertIn("RVF_CONFLICT_HOTSPOT_OWNER", r.stdout)

    def test_stale_hotspot_owner_does_not_block(self):
        self.owner.parent.mkdir(parents=True, exist_ok=True)
        dead = subprocess.Popen(["sh", "-c", "exit 0"])
        dead.wait()
        self.owner.write_text(str(dead.pid), encoding="utf-8")
        r = self.run_cmd("start", "73400321")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_stop_confirms_ap_state(self):
        r = self.run_cmd("stop")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("ap_state=0", r.stdout)
        self.assert_no_credentials(r.stdout)

    def test_stop_unconfirmed_when_ap_stays_up(self):
        r = self.run_cmd("stop", FAKE_STOP_AP="2", FAKE_AP="2")
        self.assertEqual(r.returncode, 1, r.stdout)
        self.assertIn("RVF_STOP_UNCONFIRMED", r.stdout)

    def test_avail_requires_payload(self):
        r = self.run_cmd("avail")
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertIn("RVF_PAYLOAD_OK", r.stdout)
        shutil.rmtree(self.root / "wireless")
        r = self.run_cmd("avail")
        self.assertEqual(r.returncode, 1, r.stdout)
        self.assertIn("RVF_WEB_MISSING", r.stdout)

    def test_busy_when_lock_held(self):
        flock = shutil.which("flock")
        self.lock.parent.mkdir(parents=True, exist_ok=True)
        self.lock.touch()
        with open(self.lock, "a") as fh:
            if flock:
                holder = subprocess.Popen([flock, "-n", str(self.lock), "sleep", "5"])
            else:
                self.skipTest("flock 不可用")
            try:
                # 等持有者真正拿到锁
                import time
                for _ in range(40):
                    probe = subprocess.run([flock, "-n", "-E", "99", str(self.lock), "true"])
                    if probe.returncode == 99:
                        break
                    time.sleep(0.05)
                r = self.run_cmd("status")
                self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
                self.assertIn("RVF_BUSY", r.stdout)
            finally:
                holder.kill()
                holder.wait()

    def test_lock_released_after_stop(self):
        self.assertEqual(self.run_cmd("stop").returncode, 0)
        self.assertEqual(self.run_cmd("status").returncode, 0)

    def test_owner_line_with_tick_phase_blocks(self):
        # 真实 owner 文件首行是「PID 启动tick 阶段」，不是纯数字
        self.owner.parent.mkdir(parents=True, exist_ok=True)
        self.owner.write_text("%d 123456 armed\n" % os.getpid(), encoding="utf-8")
        r = self.run_cmd("start", "73400321")
        self.assertEqual(r.returncode, 3, r.stdout)
        self.assertIn("RVF_CONFLICT_HOTSPOT_OWNER", r.stdout)

    def test_stop_accepts_idle_minus_one(self):
        # 0.4.1 在会话未就绪/已退出时给 ap_state=-1、ap_valid=0
        r = self.run_cmd("stop", FAKE_STOP_AP="-1", FAKE_AP="-1")
        self.assertEqual(r.returncode, 0, r.stdout)

    def test_invalid_command(self):
        r = self.run_cmd("frobnicate")
        self.assertEqual(r.returncode, 1)
        self.assertIn("RVF_INVALID_COMMAND", r.stdout)


if __name__ == "__main__":
    unittest.main()

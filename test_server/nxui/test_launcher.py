"""Exercise launch caching and the physical-key entry without camera commands."""
import os
import shutil
import subprocess
import tempfile
import time
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]

class LauncherTests(unittest.TestCase):
    def test_cache_refresh_and_quick_key_path(self):
        with tempfile.TemporaryDirectory(prefix="nxui-launch-") as folder:
            root = Path(folder); lab = root / "lab"; lab.mkdir(); (root / "nxui").mkdir()
            version = root / "version"; version.write_text("NX500\n1.12\n")
            log = root / "calls"
            def script(name, source):
                path = root / name; path.write_text("#!/bin/sh\n" + source); path.chmod(0o755)
            script("busybox", '''cmd="$1"; shift
case "$cmd" in
pidof) exit 1 ;;
killall) exit 0 ;;
setsid) exec "$@" ;;
nice) shift 2; exec "$@" ;;
cksum) exec cksum "$@" ;;
flock|mv|mkdir) exec "$cmd" "$@" ;;
*) echo "$cmd: applet not found" >&2; exit 127 ;;
esac
''')
            script("nxui/nxui.arm", 'echo UI "$@" >> "$CALLS"\n')
            script("filmlab.sh", f'echo EXPORT >> "$CALLS"\necho test > "${{FILMLAB_LAB:-{lab}}}/recipes.txt"\n')
            script("lut.sh", 'if [ "${LUT_STORAGE:-sd}" = internal ]; then echo internal_lut; else echo sd_lut; fi\n')
            script("gen_menu.sh", 'echo MAIN >> "$CALLS"\n')
            script("br_menu.sh", 'echo UNEXPECTED_PREPARE >> "$CALLS"\n')
            launcher = (REPO / "scripts/nxui.sh").read_text().replace("/tmp/nxui", str(root / "nxui-tmp")).replace("/mnt/mmc/nxui", str(root / "card")).replace("/opt/usr/nx-ks", str(root)).replace("/mnt/mmc/filmlab", str(lab)).replace("/etc/version.info", str(version))
            script("nxui.sh", launcher)
            shutil.copyfile(REPO / "scripts/nxstore.sh", root / "nxstore.sh")
            (root / "nxui/enabled").touch()
            recipe = lab / "recipes.json"; recipe.write_text("first")
            env = dict(os.environ, CALLS=str(log), NX_RAM=str(root / "ram"), NXWA_DATA_ROOT=str(root / 'data'),
                       NX_BB=str(root / "busybox"))
            def run(mode):
                result = subprocess.run(["sh", str(root / "nxui.sh"), mode], env=env, capture_output=True, text=True, timeout=5)
                self.assertEqual(result.returncode, 0, result.stdout+result.stderr)
            run("menu"); run("menu"); run("filmlab")
            self.assertEqual(log.read_text().splitlines().count("EXPORT"), 1)
            self.assertNotIn("UNEXPECTED_PREPARE", log.read_text())
            # ★ 启动器是 `setsid ... &` 后立即 exit 0，只看 returncode 抓不到
            #   "busybox 把 nxui.arm 当 applet" 这类静默失败。必须断言二进制真被执行。
            time.sleep(0.3)
            self.assertGreaterEqual(sum(line.startswith("UI ") for line in log.read_text().splitlines()), 1,
                                    "launcher must actually exec nxui.arm")
            recipe.write_text("other")  # same byte count; hash must detect a content change
            run("filmlab")
            self.assertEqual(log.read_text().splitlines().count("EXPORT"), 2)
            (lab / "recipes.txt").unlink(); run("filmlab")
            self.assertEqual(log.read_text().splitlines().count("EXPORT"), 3)
            self.assertIn('sd_lut', (root / 'nxui-tmp-look.rec').read_text())
            env['LUT_STORAGE'] = 'internal'
            run('filmlab')
            self.assertIn('internal_lut', (root / 'nxui-tmp-look.rec').read_text())
            self.assertNotIn('sd_lut', (root / 'nxui-tmp-look.rec').read_text())
            env.pop('LUT_STORAGE')
            recipe.rename(lab / "recipes.json.nx-prev")
            run("filmlab")
            self.assertEqual(recipe.read_text(), "other")
            self.assertEqual(log.read_text().splitlines().count("EXPORT"), 3)
            internal = root / "internal"; internal.mkdir()
            (internal / "recipes.json").write_text("internal")
            env["FILMLAB_LAB"] = str(internal)
            run("filmlab")
            time.sleep(0.3)
            self.assertTrue((internal / "recipes.txt").is_file())
            self.assertIn("--recipes " + str(internal / "recipes.txt"), log.read_text())
            env.pop("FILMLAB_LAB")
            for name in ("filmlab-select.sh", "filmlab-internal-init.sh"):
                shutil.copy(REPO / "scripts" / name, root / name)
            data_dir = root / "data/filmlab"; data_dir.mkdir(parents=True)
            (data_dir / "recipes.json").write_text("internal-auto")
            mounts = root / "mounts"; mounts.write_text("/dev/root / ext4 rw 0 0\n")
            env.update(FILMLAB_STORAGE="auto", FILMLAB_MOUNTS=str(mounts))
            run("filmlab")
            time.sleep(0.3)
            self.assertTrue((data_dir / "recipes.txt").is_file())
            self.assertIn("--recipes " + str(data_dir / "recipes.txt"), log.read_text())
            env.pop("FILMLAB_STORAGE"); env.pop("FILMLAB_MOUNTS")
            key = (REPO / "scripts/EV_EV.sh").read_text().replace("/opt/usr/nx-ks", str(root))
            script("EV_EV.sh", key)
            result = subprocess.run(["bash", str(root / "EV_EV.sh")], env=env, capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(log.read_text().splitlines().count("MAIN"), 3)
            shutil.copy(REPO / 'scripts/storage-config.sh', root / 'storage-config.sh')
            (root / 'data/storage.conf').write_text('LUT_STORAGE=internal\nFILMLAB_STORAGE=internal\n')
            run('filmlab')
            time.sleep(0.3)
            self.assertIn('--recipes ' + str(data_dir / 'recipes.txt'), log.read_text())
            self.assertIn('internal_lut', (root / 'nxui-tmp-look.rec').read_text())

if __name__ == "__main__": unittest.main(verbosity=2)

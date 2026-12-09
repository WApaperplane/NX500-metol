"""Verify the isolated upstream payload and exercise its status contract."""
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('verify_rvf041', ROOT / 'tools/extensions/verify_rvf041.py')
verify = importlib.util.module_from_spec(spec)
spec.loader.exec_module(verify)

READY = '''NXL_WIFI3
running=1
connected=1
ip=192.168.0.1
url=http://192.168.0.1:8181/
reason=RVF_READY
mode=hotspot
ap_valid=1
ap_state=2
owned=1
ssid_hex=4e58353030
password_hex=
security=none
end=NXL_WIFI_END3
'''


class PayloadTests(unittest.TestCase):
    def test_payload_pins(self):
        self.assertEqual(verify.verify(verify.ROOT), [])

    def test_corrupt_and_missing_are_rejected(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for name in verify.EXPECTED:
                path = root / name; path.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(verify.ROOT / name, path)
            shutil.copytree(verify.ROOT / 'src', root / 'src')
            self.assertEqual(verify.verify(root), [])
            (root / 'wireless/web/extra.js').write_text('changed')
            (root / 'bin/nxl-fileops').unlink()
            (root / 'src/wifi-server.c').write_text('modified')
            errors = verify.verify(root)
            self.assertTrue(any('extra.js: sha256 mismatch' in error for error in errors))
            self.assertTrue(any('nxl-fileops:' in error for error in errors))
            self.assertTrue(any('wifi-server.c: source missing or mismatch' in error for error in errors))

    @unittest.skipUnless(hasattr(os, 'geteuid') and os.geteuid() == 0 and
                         shutil.which('qemu-arm-static') and shutil.which('chroot'),
                         'requires root, chroot and qemu-user')
    def test_arm_status_on_empty_isolated_camera(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / 'tmp').mkdir()
            shutil.copy(shutil.which('qemu-arm-static'), root / 'qemu')
            shutil.copy(verify.ROOT / 'bin/nxl-wifi-server', root / 'server')
            result = subprocess.run(['chroot', str(root), '/qemu', '/server', '--rvf-status'],
                                    text=True, capture_output=True, timeout=10)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('UNSUPPORTED_CAMERA', result.stdout + result.stderr)


@unittest.skipUnless(shutil.which('cc'), 'requires a C compiler')
class StatusContractTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.binary = Path(cls.tmp.name) / 'status'
        src = Path(cls.tmp.name) / 'status.c'
        src.write_text('''#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wifi_status.h"
int main(void) {
    char input[4096]; struct nxl_wifi_status status;
    size_t n=fread(input,1,sizeof(input)-1,stdin); input[n]=0;
    return nxl_wifi_status_parse(input,&status) ? 0 : 2;
}
''')
        subprocess.run(['cc', '-O2', '-I', str(verify.ROOT / 'src'), str(src), '-o', str(cls.binary)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def parse(self, text):
        return subprocess.run([str(self.binary)], input=text, text=True, capture_output=True).returncode

    def test_valid_ready_and_bad_messages(self):
        self.assertEqual(self.parse(READY), 0)
        for data in (READY.replace('running=1\n', 'running=1\nrunning=1\n'),
                     READY.replace('ssid_hex=4e58353030', 'ssid_hex=xx'),
                     READY.replace('ip=192.168.0.1', 'ip=127.0.0.1'),
                     READY.replace('end=NXL_WIFI_END3\n', ''),
                     READY.replace('security=none', 'security=wpa2')):
            self.assertNotEqual(self.parse(data), 0)


if __name__ == '__main__':
    unittest.main()

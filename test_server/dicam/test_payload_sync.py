import pathlib
import shutil
import subprocess
import tempfile
import unittest

SCRIPT = pathlib.Path(__file__).resolve().parents[2] / 'scripts/payload-sync.sh'


class PayloadSyncTest(unittest.TestCase):
    def test_running_executable_and_user_files_survive(self):
        with tempfile.TemporaryDirectory() as folder:
            root = pathlib.Path(folder)
            source, dest = root/'source', root/'dest'
            source.mkdir(); dest.mkdir()
            shutil.copy2('/bin/sleep', dest/'program')
            shutil.copy2('/bin/true', source/'program')
            (dest/'user.conf').write_text('keep')
            (source/'.hidden').write_text('hidden')
            (source/'link').symlink_to('program')
            process = subprocess.Popen([str(dest/'program'), '30'])
            try:
                subprocess.run(['sh', str(SCRIPT), str(source), str(dest)], check=True)
                self.assertIsNone(process.poll())
                self.assertEqual((dest/'program').read_bytes(), (source/'program').read_bytes())
                self.assertEqual((dest/'user.conf').read_text(), 'keep')
                self.assertEqual((dest/'.hidden').read_text(), 'hidden')
                self.assertEqual((dest/'link').readlink(), pathlib.Path('program'))
                subprocess.run([str(dest/'program')], check=True)
            finally:
                process.terminate(); process.wait()


if __name__ == '__main__':
    unittest.main()

import importlib.util
import io
from pathlib import Path
import tarfile
import tempfile
import unittest

spec = importlib.util.spec_from_file_location("audit", Path(__file__).with_name("audit_boot_archive.py"))
audit = importlib.util.module_from_spec(spec)
spec.loader.exec_module(audit)


def add(tar, name, data):
    entry = tarfile.TarInfo(name)
    entry.size = len(data)
    tar.addfile(entry, io.BytesIO(data))


class ArchiveAuditTest(unittest.TestCase):
    def test_exact_member_and_missing(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "startup.tar"
            with tarfile.open(path, "w") as tar:
                add(tar, "./" + audit.MEMBERS[0], b"[Service]\nExecStart=/bin/true\n")
                add(tar, "../" + audit.MEMBERS[1], b"ExecStart=wrong\n")
            result = audit.inspect(path)
            self.assertEqual(result[audit.MEMBERS[0]]["directives"], ["ExecStart=/bin/true"])
            self.assertEqual(result[audit.MEMBERS[1]]["status"], "missing_or_ambiguous")

    def test_duplicate_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "startup.tar"
            with tarfile.open(path, "w") as tar:
                add(tar, audit.MEMBERS[0], b"one")
                add(tar, "./" + audit.MEMBERS[0], b"two")
            self.assertEqual(audit.inspect(path)[audit.MEMBERS[0]]["status"], "missing_or_ambiguous")


if __name__ == "__main__":
    unittest.main()

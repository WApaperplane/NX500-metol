#!/usr/bin/env python3
"""Inspect exact unit members in a saved startup tar without extracting files."""
import argparse
import hashlib
import json
import tarfile

MEMBERS = (
    "usr/lib/systemd/system/hib_post.service",
    "usr/lib/systemd/system/di-camera-app.service",
)
LIMIT = 65536


def inspect(archive):
    result = {}
    with tarfile.open(archive, "r:*") as tar:
        entries = tar.getmembers()
        for name in MEMBERS:
            found = [entry for entry in entries if entry.name in (name, "./" + name)]
            if len(found) != 1 or not found[0].isfile() or found[0].size > LIMIT:
                result[name] = {"status": "missing_or_ambiguous"}
                continue
            data = tar.extractfile(found[0]).read(LIMIT + 1)
            if len(data) != found[0].size:
                raise ValueError("incomplete archive member: " + name)
            text = data.decode("utf-8", errors="replace")
            result[name] = {
                "status": "present",
                "sha256": hashlib.sha256(data).hexdigest(),
                "directives": [line.strip() for line in text.splitlines()
                               if line.strip().startswith(("ExecStart=", "ExecStartPre=", "After=", "Wants="))],
            }
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive")
    args = parser.parse_args()
    digest = hashlib.sha256()
    with open(args.archive, "rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    print(json.dumps({"archive_sha256": digest.hexdigest(), "members": inspect(args.archive),
                      "note": "File contents only; active systemd state and execution are not established."},
                     ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Run the existing A2 protocol harness against a supplied raw P7 image.

The harness stubs the profile application entry; it does not test the
Reframe profile routine or prove the integrated firmware is safe to flash.
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('p7', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='reframe-a2-qemu-') as folder:
        work = Path(folder)
        subprocess.run(['python3', str(HERE / 'extract_a2.py'), str(args.p7.resolve()), str(work)], check=True)
        shutil.copyfile(HERE / 'a2_harness.s', work / 'a2_harness.s')
        subprocess.run(['arm-linux-gnueabihf-as', '-o', 'a2h.o', 'a2_harness.s'], cwd=work, check=True)
        subprocess.run(['arm-linux-gnueabihf-ld', '-Ttext=0x10000', '-e', '_start', '-o', 'a2h.elf', 'a2h.o'], cwd=work, check=True)
        with (work / 'out.bin').open('wb') as output, (work / 'err.txt').open('wb') as errors:
            subprocess.run(['qemu-arm-static', './a2h.elf'], cwd=work, stdout=output, stderr=errors, check=True)
        subprocess.run(['python3', str(HERE / 'check_a2.py'), str(work)], check=True)
    print('Scope: protocol path with stubbed profile application, not an integration test.')


if __name__ == '__main__':
    main()

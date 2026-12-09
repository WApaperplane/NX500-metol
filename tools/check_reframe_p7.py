#!/usr/bin/env python3
"""Read-only assessment of a raw NX500 P7 image for Metol compatibility.

This identifies patch bytes, not the actual behaviour of a running camera.
"""
import argparse
import hashlib
from pathlib import Path

A2 = {
    0x510B0: bytes.fromhex('1301ffea'),
    0x4CD30: bytes.fromhex('fe11ffeb'),
    0x11504: bytes.fromhex('133e40e20b0053e3a0ff008a000081e50000a0e317ff00ea'),
    0x11530: bytes.fromhex('70402de94d4f41e2060054e30300009a070054e30700000a7040bde8731503ea005092e5dc0084e20510a0e16a4e01eb0000a0e37080bde8da00a0e30a10a0e3654e01eb4f0101eb0000a0e37080bde8'),
}
REFRAME_SIGNATURE = bytes.fromhex('50315043')


def inspect(data):
    if len(data) < 0x179340:
        raise ValueError('Input is too short to be an NX500 P7 image')
    matches = {offset: data[offset:offset + len(code)] == code
               for offset, code in A2.items()}
    return matches, data[0x17933c:0x179340] == REFRAME_SIGNATURE


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('p7', type=Path, help='raw P7 partition, not an SLP firmware package')
    args = parser.parse_args()
    data = args.p7.read_bytes()
    matches, reframe = inspect(data)
    print('sha256:', hashlib.sha256(data).hexdigest())
    for address, ok in matches.items():
        print(f'A2 0x{address:06x}:', 'match' if ok else 'not matched')
    print('A2:', 'all patch bytes match' if all(matches.values()) else 'not established')
    print('Reframe LUT signature:', 'present' if reframe else 'not detected')
    print('Static bytes alone do not establish compatibility or active LUT state.')
    return 0 if all(matches.values()) else 1


if __name__ == '__main__':
    raise SystemExit(main())

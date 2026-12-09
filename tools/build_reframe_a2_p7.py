#!/usr/bin/env python3
"""Build an offline P7 research artifact; this does not create flashable firmware."""
import argparse
import hashlib
from pathlib import Path
from check_reframe_p7 import A2, inspect

STOCK = 'f8e417cb5b55768851ba7e2b8017d3a98dc0b0c8444cc0a5061265cc08dbbf7f'
REFRAME = '0f71424b46240834ed25fbbdb0788e13f57c03f58bb3c095daf3d049980f3de4'


def digest(data):
    return hashlib.sha256(data).hexdigest()


def merge(stock, reframe):
    if digest(stock) != STOCK or digest(reframe) != REFRAME:
        raise ValueError('Expected exact stock 1.12 and Reframe 1.53 P7 images')
    out = bytearray(reframe)
    for offset, patch in A2.items():
        end = offset + len(patch)
        if reframe[offset:end] != stock[offset:end]:
            raise ValueError(f'Reframe already modifies A2 region 0x{offset:x}')
        out[offset:end] = patch
    changes = {i for i, (a, b) in enumerate(zip(reframe, out)) if a != b}
    allowed = {i for start, patch in A2.items() for i in range(start, start + len(patch))}
    if not changes or not changes <= allowed or not all(inspect(out)[0].values()):
        raise ValueError('P7 verification failed')
    return bytes(out), len(changes)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('stock', type=Path)
    parser.add_argument('reframe', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    result, changed = merge(args.stock.read_bytes(), args.reframe.read_bytes())
    with args.output.open('xb') as dest:
        dest.write(result)
    print(f'RESEARCH ONLY: {changed} changed bytes; sha256={digest(result)}')
    print('A2 calls Reframe-modified 0x80051ab8; behavior requires emulation and device validation.')


if __name__ == '__main__':
    main()

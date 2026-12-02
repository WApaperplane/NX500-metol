"""Sweep the frame-format assumptions that the model input depends on.

The 96x64 head is fed by portrait_input_view(), which assumes studio-range
BT.601 luma and NV12 (Cb first) chroma. A wrong assumption here shows up as a
uniformly low confidence rather than an obvious colour cast, so the four
variants are scored side by side before a fixture is trusted.

Usage:
    python fixtures/sweep_format.py out/host/face96_all.dll fixtures/src/lena.jpg
"""

import ctypes
import struct
import sys
from pathlib import Path

import numpy as np
from PIL import Image

WIDTH, HEIGHT = 528, 352
FACE_LIMIT = 10


class Box(ctypes.Structure):
    _fields_ = [("x", ctypes.c_float), ("y", ctypes.c_float),
                ("right", ctypes.c_float), ("bottom", ctypes.c_float),
                ("eyes", ctypes.c_float * 4), ("score", ctypes.c_uint32)]


def planes(image, full_range, swap_uv):
    a = np.asarray(image.convert("RGB"), dtype=np.float32)
    r, g, b = a[..., 0], a[..., 1], a[..., 2]
    if full_range:
        y = 0.299 * r + 0.587 * g + 0.114 * b
    else:
        y = 16.0 + (65.481 * r + 128.553 * g + 24.966 * b) / 255.0
    cb = 128.0 + (-37.797 * r - 74.203 * g + 112.000 * b) / 255.0
    cr = 128.0 + (112.000 * r - 93.786 * g - 18.214 * b) / 255.0
    if swap_uv:
        cb, cr = cr, cb
    h, w = a.shape[:2]
    h -= h & 1
    w -= w & 1
    luma = np.full((HEIGHT, WIDTH), 128, dtype=np.uint8)
    chrm = np.full((HEIGHT // 2, WIDTH // 2, 2), 128, dtype=np.uint8)
    left = ((WIDTH - w) // 2) & ~1
    top = ((HEIGHT - h) // 2) & ~1
    luma[top:top + h, left:left + w] = np.clip(y[:h, :w] + .5, 0, 255).astype(np.uint8)
    for axis, value in ((0, cb), (1, cr)):
        cell = value[:h, :w].reshape(h // 2, 2, w // 2, 2).mean(axis=(1, 3))
        chrm[top // 2:top // 2 + h // 2, left // 2:left // 2 + w // 2, axis] = \
            np.clip(cell + .5, 0, 255).astype(np.uint8)
    return luma.tobytes() + chrm.tobytes()


def best(lib, frame):
    work = lib.portrait_alloc()
    buf = ctypes.create_string_buffer(frame, len(frame))
    lib.portrait_prepare_frame(ctypes.c_void_p(work), buf)
    boxes = (Box * FACE_LIMIT)()
    count = lib.portrait_evaluate(ctypes.c_void_p(work), boxes, None)
    lib.portrait_free(ctypes.c_void_p(work))
    if not count:
        return 0, 0.0
    top = max(boxes[:count], key=lambda b: b.score)
    return count, top.score / (65535.0 * 65535.0)


def main():
    lib = ctypes.CDLL(str(Path(sys.argv[1]).resolve()))
    lib.portrait_alloc.restype = ctypes.c_void_p
    lib.portrait_prepare_frame.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    lib.portrait_evaluate.restype = ctypes.c_uint
    lib.portrait_evaluate.argtypes = [ctypes.c_void_p, ctypes.POINTER(Box), ctypes.c_void_p]
    lib.portrait_free.argtypes = [ctypes.c_void_p]

    photo = Image.open(sys.argv[2])
    for scale in (float(s) for s in (sys.argv[3:] or ["0.65"])):
        image = photo.resize((round(photo.width * scale), round(photo.height * scale)),
                             Image.LANCZOS)
        for full_range in (False, True):
            for swap_uv in (False, True):
                frame = planes(image, full_range, swap_uv)
                count, score = best(lib, frame)
                print(f"scale {scale:.2f}  {'full  ' if full_range else 'studio'}"
                      f"  {'VU' if swap_uv else 'UV'}  boxes={count:2d}  best={score:.4f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

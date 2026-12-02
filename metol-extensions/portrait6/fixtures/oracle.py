"""Run the 96x64 face model natively so fixtures can be checked before replay.

The model is integer-only, so a host build of portrait/search.c produces the
same detections as the ARM build that ships. That makes this the cheap oracle:
iterate on a candidate frame here, then confirm once in the Unicorn replay of
the real .so.

Usage:
    python fixtures/oracle.py out/host/face96.dll fixtures/face.nv12
"""

import ctypes
import sys
from pathlib import Path

WIDTH, HEIGHT = 528, 352
FRAME_BYTES = WIDTH * HEIGHT * 3 // 2
FACE_LIMIT = 10


class Box(ctypes.Structure):
    _fields_ = [("x", ctypes.c_float), ("y", ctypes.c_float),
                ("right", ctypes.c_float), ("bottom", ctypes.c_float),
                ("eyes", ctypes.c_float * 4), ("score", ctypes.c_uint32)]


def detect(lib, frame):
    work = lib.portrait_alloc()
    if not work:
        raise SystemExit("portrait_alloc failed")
    buf = ctypes.create_string_buffer(frame, len(frame))
    lib.portrait_prepare_frame(ctypes.c_void_p(work), buf)
    boxes = (Box * FACE_LIMIT)()
    count = lib.portrait_evaluate(ctypes.c_void_p(work), boxes, None)
    lib.portrait_free(ctypes.c_void_p(work))
    return [(b.x, b.y, b.right, b.bottom, b.score,
             b.right - b.x, b.bottom - b.y) for b in boxes[:count]]


def main():
    lib = ctypes.CDLL(str(Path(sys.argv[1]).resolve()))
    lib.portrait_alloc.restype = ctypes.c_void_p
    lib.portrait_alloc.argtypes = []
    lib.portrait_free.argtypes = [ctypes.c_void_p]
    lib.portrait_prepare_frame.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    lib.portrait_evaluate.restype = ctypes.c_uint
    lib.portrait_evaluate.argtypes = [ctypes.c_void_p, ctypes.POINTER(Box), ctypes.c_void_p]

    for path in sys.argv[2:]:
        frame = Path(path).read_bytes()
        if len(frame) != FRAME_BYTES:
            raise SystemExit(f"{path}: {len(frame)} B, expected {FRAME_BYTES}")
        found = detect(lib, frame)
        print(f"{path}: {len(found)} box(es)")
        for x, y, right, bottom, score, w, h in found:
            ok = "ok" if (x >= 0 and y >= 0 and right <= WIDTH and bottom <= HEIGHT
                          and w >= 18 and h >= 18) else "REJECTED"
            print(f"   ({x:7.2f},{y:7.2f})-({right:7.2f},{bottom:7.2f}) "
                  f"{w:6.2f}x{h:6.2f} score={score} {ok}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

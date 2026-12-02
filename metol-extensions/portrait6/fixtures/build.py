"""Write the NV12 fixtures the replay drives, plus the boxes they must produce.

Frames are 528x352 packed Y then interleaved CbCr, exactly what di-camera-app
hands the detector. Detection is done here by the host build of the same
portrait/search.c that ships in the .so, so the manifest records what the ARM
binary has to agree with.

The 96x64 head only fires on large faces: confidence rises from 0.05 at 90 px
tall to 0.76 at 260 px, against a 0.25 threshold (PORTRAIT_SCORE_LIMIT =
(0.5*65535)^2). 340 px collapses again to 0.14. Every frame therefore fixes the
face height explicitly instead of scaling the whole photo.

Usage:
    PYTHONPATH=<numpy+pillow> python fixtures/build.py --model out/host/face96.dll

The host model comes from:
    zig cc -O2 -shared -o out/host/face96.dll -DPORTRAIT_CAMERA_LIBRARY \
        -DPORTRAIT_CENTER -DPORTRAIT_SCORE_LIMIT=1073709056U -DPORTRAIT_FACE_RECALL \
        -I weights/faces-96x64 -I eye-af/src portrait/search.c
"""

import argparse
import ctypes
import json
from pathlib import Path

import numpy as np
from PIL import Image

HERE = Path(__file__).resolve().parent
WIDTH, HEIGHT = 528, 352
FRAME_BYTES = WIDTH * HEIGHT * 3 // 2
FACE_LIMIT = 10
SCORE_LIMIT = 1073709056          # PORTRAIT_SCORE_LIMIT used for the 96x64 head
BACKGROUND = 118


class Box(ctypes.Structure):
    _fields_ = [("x", ctypes.c_float), ("y", ctypes.c_float),
                ("right", ctypes.c_float), ("bottom", ctypes.c_float),
                ("eyes", ctypes.c_float * 4), ("score", ctypes.c_uint32)]


def to_nv12(rgb):
    """Full canvas -> packed Y + interleaved UV, studio-range BT.601."""
    a = np.asarray(rgb, dtype=np.float32)
    r, g, b = a[..., 0], a[..., 1], a[..., 2]
    y = 16.0 + (65.481 * r + 128.553 * g + 24.966 * b) / 255.0
    cb = 128.0 + (-37.797 * r - 74.203 * g + 112.000 * b) / 255.0
    cr = 128.0 + (112.000 * r - 93.786 * g - 18.214 * b) / 255.0
    h, w = a.shape[0] & ~1, a.shape[1] & ~1
    luma = np.clip(y[:h, :w] + .5, 0, 255).astype(np.uint8)
    chrm = np.empty((h // 2, w // 2, 2), dtype=np.uint8)
    for axis, value in ((0, cb), (1, cr)):
        cell = value[:h, :w].reshape(h // 2, 2, w // 2, 2).mean(axis=(1, 3))
        chrm[..., axis] = np.clip(cell + .5, 0, 255).astype(np.uint8)
    return luma.tobytes() + chrm.tobytes()


def face_patch(photo, origin, height):
    """Crop 3:2 around a face and resample so the face is `height` pixels tall."""
    x0, y0, x1, y1 = origin
    w, h = x1 - x0, y1 - y0
    scale = height / h
    source = (max(0, round(x0 - w * .5)), max(0, round(y0 - h * .55)),
              min(photo.width, round(x1 + w * .5)), min(photo.height, round(y1 + h * .55)))
    crop = photo.crop(source)
    return crop.resize((max(2, round(crop.width * scale)),
                        max(2, round(crop.height * scale))), Image.LANCZOS)


def compose(pieces):
    """Paste each patch so its own centre lands on the requested frame point."""
    canvas = Image.new("RGB", (WIDTH, HEIGHT), (BACKGROUND, BACKGROUND, BACKGROUND))
    for patch, (cx, cy) in pieces:
        canvas.paste(patch, (cx - patch.width // 2, cy - patch.height // 2))
    return canvas


def detect(lib, frame):
    work = lib.portrait_alloc()
    buf = ctypes.create_string_buffer(frame, len(frame))
    lib.portrait_prepare_frame(ctypes.c_void_p(work), buf)
    boxes = (Box * FACE_LIMIT)()
    count = lib.portrait_evaluate(ctypes.c_void_p(work), boxes, None)
    lib.portrait_free(ctypes.c_void_p(work))
    kept = []
    for b in boxes[:count]:
        if not (b.x >= 0 and b.y >= 0 and b.right <= WIDTH and b.bottom <= HEIGHT
                and b.right - b.x >= 18 and b.bottom - b.y >= 18):
            continue
        x, y = int(b.x + .5), int(b.y + .5)
        kept.append({"x": x, "y": y,
                     "w": int(b.right + .5) - x, "h": int(b.bottom + .5) - y,
                     "score": b.score})
    return kept


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--model", type=Path, default=HERE.parent / "out/host/face96.dll")
    cli.add_argument("--out", type=Path, default=HERE)
    args = cli.parse_args()

    lib = ctypes.CDLL(str(args.model.resolve()))
    lib.portrait_alloc.restype = ctypes.c_void_p
    lib.portrait_alloc.argtypes = []
    lib.portrait_free.argtypes = [ctypes.c_void_p]
    lib.portrait_prepare_frame.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
    lib.portrait_evaluate.restype = ctypes.c_uint
    lib.portrait_evaluate.argtypes = [ctypes.c_void_p, ctypes.POINTER(Box), ctypes.c_void_p]

    lena = Image.open(HERE / "src/lena.jpg").convert("RGB")
    messi = Image.open(HERE / "src/messi5.jpg").convert("RGB")
    LENA = (97, 182, 261, 378)
    MESSI = (220, 84, 280, 153)

    frames = {
        # A portrait that fills the crop, the case the head is calibrated for.
        "face": [(face_patch(lena, LENA, 200), (264, 176))],
        # Two faces: the enrolment loop must emit both, six times each.
        "two_faces": [(face_patch(lena, LENA, 150), (150, 176)),
                      (face_patch(messi, MESSI, 150), (378, 176))],
        # Same portrait, far too small for the head: no box, no enrolment.
        "face_small": [(face_patch(lena, LENA, 90), (264, 176))],
        # No face at all.
        "blank": [],
    }

    manifest = {}
    for name, pieces in frames.items():
        canvas = compose(pieces)
        frame = to_nv12(canvas)
        if len(frame) != FRAME_BYTES:
            raise SystemExit(f"{name}: {len(frame)} B, expected {FRAME_BYTES}")
        path = args.out / f"{name}.nv12"
        path.write_bytes(frame)
        boxes = detect(lib, frame)
        canvas.save(args.out / f"{name}.png")
        manifest[name] = {"bytes": len(frame), "boxes": boxes}
        detail = ", ".join(f"({b['x']},{b['y']},{b['w']},{b['h']}) score={b['score']}"
                           for b in boxes) or "none"
        print(f"{name:11s} {len(boxes)} box  {detail}")

    (args.out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print(f"\nthreshold {SCORE_LIMIT} ({SCORE_LIMIT / 65535 ** 2:.3f} normalised)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

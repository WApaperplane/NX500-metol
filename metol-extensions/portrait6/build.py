"""Rebuild the clean 0.4.1 eye library using an NX500 1.12 library directory."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parent
EYE = ROOT / "eye-af/src"
PORTRAIT = ROOT / "portrait"
NATIVE = PORTRAIT / "native"
WEIGHTS = ROOT / "weights"
MODEL_FUNCTIONS = (
    "alloc", "free", "input", "once", "once_features", "patch_features", "region_features",
    "prepare_frame", "prepare_region", "evaluate", "plan_frame",
)


def build(zig, stock_libs, compiler_rt, output):
    features = [
        "-DNXL_PORTRAIT_EYES", "-DNXL_PORTRAIT_STABILIZE", "-DNXL_PORTRAIT_FACE_RECALL",
        "-DNXL_PORTRAIT_FACE_HOLD", "-DNXL_PORTRAIT_EYE_GAP", "-DNXL_PORTRAIT_RELEASE",
    ]
    eye = ["-O2", "-DNXL_EYE_YUNET", "-I", WEIGHTS / "eye32"]
    search = ["-DPORTRAIT_CAMERA_LIBRARY", "-I", EYE]
    refined = [
        *search, "-DPORTRAIT_STRETCH", "-DPORTRAIT_REGION_BENCH",
        f"-DPORTRAIT_SCORE_LIMIT={round((.45 * 65535) ** 2)}U", "-I", WEIGHTS / "eyes-64x64",
        *(f"-Dportrait_{name}=portrait64_{name}" for name in MODEL_FUNCTIONS),
    ]
    inputs = (
        ("eye-af", EYE / "eye-af.c", [*eye, "-DNXL_PORTRAIT_FACE", *features, "-I", NATIVE, "-I", EYE]),
        ("eye32", EYE / "eye_yunet.c", eye),
        ("bridge", NATIVE / "face-bridge.c", [*features, "-I", NATIVE, "-I", EYE]),
        ("face96", PORTRAIT / "search.c", [*search, "-DPORTRAIT_CENTER", "-DPORTRAIT_SCORE_LIMIT=1073709056U",
                                         "-I", WEIGHTS / "faces-96x64", "-DPORTRAIT_FACE_RECALL"]),
        ("eye64", PORTRAIT / "search.c", refined),
        ("eye-choice", NATIVE / "portrait-eyes.c", [*features, "-I", NATIVE, "-I", EYE]),
    )
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="portrait6-arm-") as directory:
        cache = Path(directory)
        env = dict(os.environ, ZIG_GLOBAL_CACHE_DIR=str(cache / "zig-global"),
                   ZIG_LOCAL_CACHE_DIR=str(cache / "zig-local"), ZIG_LIB_DIR=str(zig.resolve().parent / "lib"))
        objects = []
        for name, source, options in inputs:
            target = Path(directory) / (name + ".o")
            subprocess.run([zig, "cc", "-O3", "-Wall", "-Wextra", "-Werror", "-target", "arm-linux-gnueabi.2.13",
                            "-mcpu=cortex_a9", "-fPIC", "-c", *options, source, "-o", target],
                           env=env, check=True, timeout=60)
            objects.append(target)
        libs = [stock_libs / name for name in ("libc.so.6", "libdl.so.2", "librt.so.1", "libm.so.6")]
        subprocess.run([zig, "ld.lld", "--threads=1", "-m", "armelf_linux_eabi", "-shared", "--hash-style=sysv",
                        "-z", "relro", "-z", "now", "-soname", "nxl-eye-af.so", "--strip-all",
                        "-T", EYE / "nx500-arm-reloc.ld", "--version-script=" + str(NATIVE / "exports.map"),
                        "-o", output, *objects, compiler_rt, *libs], env=env, check=True, timeout=60)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--zig", type=Path, required=True)
    cli.add_argument("--stock-libs", type=Path, required=True)
    cli.add_argument("--compiler-rt", type=Path, required=True)
    cli.add_argument("--output", type=Path, required=True)
    args = cli.parse_args()
    build(args.zig, args.stock_libs, args.compiler_rt, args.output)

"""Build the two production Portrait6 autofocus executables."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parent
LOW_LIGHT = ROOT / "portrait/low-light"
CAMERA = ROOT / "portrait/camera"
COMMON = ROOT / "common"
FEATURES = (
    "-DNXL_AF_PHASE_TRACE", "-DNXL_AF_FOLLOW_ONLY", "-DNXL_AF_PHASE_HOLD",
    "-DNXL_AF_PHASE_HOLD_CONTRAST", "-DNXL_AF_NORMAL",
)


def build(zig, crt, libc, compiler_rt, output):
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="portrait6-af-arm-") as directory:
        scratch = Path(directory)
        env = dict(os.environ, ZIG_GLOBAL_CACHE_DIR=str(scratch / "zig-global"),
                   ZIG_LOCAL_CACHE_DIR=str(scratch / "zig-local"), ZIG_LIB_DIR=str(zig.resolve().parent / "lib"))
        target = [zig, "cc", "-target", "arm-linux-musleabi", "-mcpu=cortex_a9"]
        sections = [*target, "-Os", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                    "-ffunction-sections", "-fdata-sections", "-I", LOW_LIGHT, *FEATURES]
        transport = scratch / "af-trial-host.o"
        subprocess.run([*sections, "-g", "-I", ROOT / "core/src", "-Wno-misleading-indentation",
                        "-c", LOW_LIGHT / "af-trial-host.c", "-o", transport], env=env, check=True, timeout=60)
        objects = []
        for source in (LOW_LIGHT / "af_normal_runtime.c", CAMERA / "frames.c", CAMERA / "timing.c"):
            obj = scratch / (source.stem + ".o")
            subprocess.run([*sections, "-DNXL_CONTRAST_EYE_DETAIL", "-I", ROOT / "af-inputs", "-isystem", COMMON,
                            "-c", source, "-o", obj], env=env, check=True, timeout=60)
            objects.append(obj)
        for name, inputs in [("af-runtime.arm", objects), ("af-transport.arm", [transport])]:
            exe = scratch / name
            subprocess.run([zig, "ld.lld", "--threads=1", "-m", "armelf_linux_eabi", "-static",
                            "-e", "_start", "--gc-sections", "-o", exe, crt, *inputs, "--start-group",
                            libc, compiler_rt, "--end-group"], env=env, check=True, timeout=60)
            subprocess.run([zig, "objcopy", "--strip-all", exe, output / name],
                           env=env, check=True, timeout=30)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    for name in ("zig", "crt", "libc", "compiler-rt", "output"):
        cli.add_argument("--" + name, type=Path, required=True)
    args = cli.parse_args()
    build(args.zig, args.crt, args.libc, args.compiler_rt, args.output)

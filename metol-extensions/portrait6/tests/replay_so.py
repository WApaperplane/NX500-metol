"""Drive the production nxl-eye-af.so inside Unicorn and audit every store.

The artefact under test is the exact shared object that would be deployed, so
its relocations, TLS module index and import thunks all execute for real. Only
the libc functions it imports and the camera endpoints it replaces are modelled.

The model reproduces the real call chain rather than the short path:

    camera -> FaceDetection            (our export)
                 -> stock FaceDetection (model, via an ARM thunk)
                        -> sdic_fd_find_run  (our export)
                               -> stock find (model) -> sdic_fd_scan x2
                        -> publish result
                 -> publish eye box

Two passes of sdic_fd_scan are issued per find because the stock scanner
rescans after pruning. The first must enrol every box six times (the native
cluster filter needs six supports); the second must return 0 and enrol nothing.

Frames come from fixtures/*.nv12, whose expected boxes were produced by the
host build of the same portrait/search.c, so the ARM binary is checked against
an independent run of identical source.

Every store is checked against the regions the library may touch, so an
out-of-bounds write is reported with its exact address instead of silently
corrupting the model.

Usage:
    python tests/replay_so.py out/nxl-eye-af.so
"""

import json
import struct
import sys
from pathlib import Path

from elftools.elf.elffile import ELFFile
from unicorn import (Uc, UcError, UC_ARCH_ARM, UC_HOOK_CODE, UC_HOOK_MEM_WRITE,
                     UC_MODE_ARM, UC_PROT_ALL)
from unicorn.arm_const import (UC_ARM_REG_C1_C0_2, UC_ARM_REG_FPEXC,
                               UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0,
                               UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
                               UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_SP,
                               UC_CPU_ARM_CORTEX_A9)

import thunks_gen

HERE = Path(__file__).resolve().parent
FIXTURES = HERE.parent / "fixtures"
PAGE = 0x1000
STOP = 0x08000000

LIB_BASE = 0x40000000
STACK_BASE, STACK_SIZE = 0x70000000, 0x00040000
STACK_TOP = STACK_BASE + STACK_SIZE
HEAP_BASE, HEAP_SIZE = 0x71000000, 0x00400000
TLS_BASE, TLS_SIZE = 0x73000000, 0x00002000
POOL_BASE, POOL_SIZE = 0x73200000, 0x00002000
DATA_BASE = 0x74000000
OBJ_BASE = 0x74200000
FRAME_BASE = 0x74400000
SCRATCH_BASE = 0x74600000
THUNK_BASE = 0x76000000          # libc stubs, 16 bytes each
THUNK_CODE = THUNK_BASE + PAGE   # the two stock entry points

FD_FACE_STRIDE = 0x14
FD_ANGLE = 0x258
FD_RESULT_PTR = 0x78
FD_RESULT_BYTES = 0x444
FD_HISTORY = 0x7c
FD_MAIN = 0x398
FD_COUNT = 0x39c
FD_VALID = 0x3a0
FD_SELF_SHOT = 0x44a
FD_SMILE = 0x44b
FD_WINK = 0x44c
FD_METER_Y = 0x488
FD_SHARED_BYTES = 0x494
FD_FRAME = 0x45c
FD_WIDTH, FD_HEIGHT = 528, 352
OWNER_BYTES = 0x4c0
FRAME_BYTES = FD_WIDTH * FD_HEIGHT * 3 // 2
NATIVE_CLUSTER_SUPPORT = 6
NATIVE_DETECTOR_SCORE = 11900

FACE = "_ZN20CFaceDetection_Linux13FaceDetectionEPhiiii"
FIND = "_Z16sdic_fd_find_runPhiiii"
SCAN = "_Z12sdic_fd_scanP7PYRAMIDP13DETECTOR_INFOP7SMyRectb"
ENROLL = "_Z14sdic_fd_enrolliiiiii"
LUMA = "_ZN20CFaceDetection_Linux26CalcAverageYdataOfMainFaceEPhiiR13LIBIF_FD_INFO"
CHROMA = "_ZN20CFaceDetection_Linux28CalcAverageCbrdataOfMainFaceEPhiiR13LIBIF_FD_INFO"
UI_GET = "_Z12UI_Get_Value14eUI_VALUE_ITEM"
EYE_DETECT = "SDIC_EyeDetection"

RTLD_NEXT = 0xFFFFFFFF

R_ARM_ABS32, R_ARM_GLOB_DAT, R_ARM_JUMP_SLOT, R_ARM_RELATIVE = 2, 21, 22, 23
R_ARM_TLS_DTPMOD32 = 17


def cstr(cpu, addr, limit=256):
    out = bytearray()
    while len(out) < limit:
        b = cpu.mem_read(addr + len(out), 1)
        if b == b"\x00":
            break
        out += b
    return out.decode("latin1")


def s32(v):
    return struct.unpack("<i", struct.pack("<I", v & 0xFFFFFFFF))[0]


class Camera:
    """di-camera-app side model: libc, the owner block and its endpoints."""

    def __init__(self, cpu):
        self.cpu = cpu
        self.time_ns = 0
        self.pid = 37
        self.face_mode = 1
        self.af_mode = 0
        self.face_count = 1
        self.has_eye = 1
        self.face_box = [120, 94, 92, 102]
        self.eye_box = [140, 120, 16, 12]
        self.face_rc = 0
        self.find_rc = 0
        self.resume_token = 1
        self.drop = set()
        self.calls = {"stock_face": 0, "stock_find": 0, "stock_scan": 0,
                      "enroll": 0, "ui_get": 0, "write": 0}
        self.enrolled = []
        self.dlsym_requests = []

    # ---- libc -----------------------------------------------------------
    def clock_gettime(self, uc):
        self.time_ns += 1_000_000
        ts = self.time_ns
        uc.mem_write(uc.reg_read(UC_ARM_REG_R1),
                     struct.pack("<II", ts // 1_000_000_000, ts % 1_000_000_000))
        uc.reg_write(UC_ARM_REG_R0, 0)

    def open(self, uc):
        path = cstr(uc, uc.reg_read(UC_ARM_REG_R0))
        ok = self.resume_token and path == "/tmp/nx-lut-lite/eye-af.resume-ready"
        uc.reg_write(UC_ARM_REG_R0, 10 if ok else 0xFFFFFFFF)

    def read(self, uc):
        if uc.reg_read(UC_ARM_REG_R0) != 10:
            uc.reg_write(UC_ARM_REG_R0, 0xFFFFFFFF)
            return
        blob = ("%d\n" % self.pid).encode()
        uc.mem_write(uc.reg_read(UC_ARM_REG_R1), blob)
        uc.reg_write(UC_ARM_REG_R0, len(blob))

    def close(self, uc):
        uc.reg_write(UC_ARM_REG_R0, 0)

    def getpid(self, uc):
        uc.reg_write(UC_ARM_REG_R0, self.pid)

    def snprintf(self, uc):
        dst, cap = uc.reg_read(UC_ARM_REG_R0), uc.reg_read(UC_ARM_REG_R1)
        fmt = cstr(uc, uc.reg_read(UC_ARM_REG_R2))
        text = b""
        if fmt == "%ld\n":
            text = ("%d\n" % s32(uc.reg_read(UC_ARM_REG_R3))).encode()
        text = text[:max(cap - 1, 0)]
        if text:
            uc.mem_write(dst, text + b"\x00")
        uc.reg_write(UC_ARM_REG_R0, len(text))

    def readlink(self, uc):
        dst, cap = uc.reg_read(UC_ARM_REG_R1), uc.reg_read(UC_ARM_REG_R2)
        blob = b"/usr/apps/com.samsung.di-camera-app/bin/di-camera-app"
        blob = blob[:max(cap - 1, 0)]
        uc.mem_write(dst, blob)
        uc.reg_write(UC_ARM_REG_R0, len(blob))

    def strcmp(self, uc):
        a = cstr(uc, uc.reg_read(UC_ARM_REG_R0))
        b = cstr(uc, uc.reg_read(UC_ARM_REG_R1))
        uc.reg_write(UC_ARM_REG_R0, 0 if a == b else (1 if a > b else -1))

    def lroundf(self, uc):
        from unicorn.arm_const import UC_ARM_REG_S0
        v = struct.unpack("<f", struct.pack("<I", uc.reg_read(UC_ARM_REG_S0)))[0]
        uc.reg_write(UC_ARM_REG_R0, int(v + 0.5) if v >= 0 else -int(-v + 0.5))

    # ---- camera ---------------------------------------------------------
    def enter(self, name):
        """Stock entry points are ARM thunks, so they report here instead."""
        self.calls[name] = self.calls.get(name, 0) + 1

    def stock_find(self, uc):
        """The original sdic_fd_find_run, reached through dlsym."""
        self.calls["stock_find"] += 1
        uc.reg_write(UC_ARM_REG_R0, self.find_rc)

    def stock_scan(self, uc):
        self.calls["stock_scan"] += 1
        uc.reg_write(UC_ARM_REG_R0, 0)

    def enroll(self, uc):
        """enroll(slot, x, y, w, h, score): the last two ride on the stack."""
        self.calls["enroll"] += 1
        stack = uc.reg_read(UC_ARM_REG_SP)
        height, score = struct.unpack("<2i", bytes(uc.mem_read(stack, 8)))
        self.enrolled.append((s32(uc.reg_read(UC_ARM_REG_R0)),
                              s32(uc.reg_read(UC_ARM_REG_R1)),
                              s32(uc.reg_read(UC_ARM_REG_R2)),
                              s32(uc.reg_read(UC_ARM_REG_R3)),
                              height, score))

    def ui_get(self, uc):
        self.calls["ui_get"] += 1
        item = uc.reg_read(UC_ARM_REG_R0)
        uc.reg_write(UC_ARM_REG_R0,
                     self.face_mode if item == 0x1fb else
                     self.af_mode if item == 0xe3 else 0)

    def meter(self, uc):
        uc.reg_write(UC_ARM_REG_R0, 0)

    def write_result(self, uc):
        """Tail of the stock detector: publish into owner->result."""
        self.calls["write"] += 1
        self.calls["stock_face"] += 1
        owner = uc.reg_read(UC_ARM_REG_R0)
        priv = struct.unpack("<I", uc.mem_read(owner + FD_RESULT_PTR, 4))[0]
        if priv:
            uc.mem_write(priv, struct.pack("<4i", *self.face_box))
            uc.mem_write(priv + FD_COUNT, struct.pack("<I", self.face_count))
            uc.mem_write(priv + FD_VALID, b"\x01")
            if self.has_eye:
                uc.mem_write(priv + 0xc8, struct.pack("<4i", *self.eye_box))
                uc.mem_write(priv + 0xd8, b"\x01")
            uc.mem_write(priv + FD_FRAME,
                         struct.pack("<I", struct.unpack(
                             "<I", uc.mem_read(priv + FD_FRAME, 4))[0] + 1))
            uc.mem_write(owner + FD_HISTORY, bytes(uc.mem_read(priv, FD_RESULT_BYTES)))
        uc.reg_write(UC_ARM_REG_R0, self.face_rc)


class Stubs:
    def __init__(self, cpu):
        self.cpu = cpu
        self.addr = {}
        self.handlers = {}
        self.next = THUNK_BASE
        cpu.mem_map(THUNK_BASE, PAGE * 2, UC_PROT_ALL)

    def cell(self, handler, name=None):
        a = self.next
        self.next += 16
        if name:
            self.addr[name] = a
        self.handlers[a] = handler
        self.cpu.mem_write(a, b"\x1e\xff\x2f\xe1")      # bx lr
        self.cpu.hook_add(UC_HOOK_CODE, self._enter, begin=a, end=a)
        return a

    def _enter(self, uc, address, size, _user):
        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
        self.handlers[address](uc)


def load(so):
    elf = ELFFile(so.open("rb"))
    cpu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    cpu.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_A9)
    cpu.reg_write(UC_ARM_REG_C1_C0_2, 0x00f00000)
    cpu.reg_write(UC_ARM_REG_FPEXC, 0x40000000)

    loads = [s for s in elf.iter_segments() if s["p_type"] == "PT_LOAD"]
    lo = min(s["p_vaddr"] for s in loads) & ~(PAGE - 1)
    hi = (max(s["p_vaddr"] + s["p_memsz"] for s in loads) + PAGE - 1) & ~(PAGE - 1)
    cpu.mem_map(LIB_BASE + lo, hi - lo, UC_PROT_ALL)
    for seg in loads:
        cpu.mem_write(LIB_BASE + seg["p_vaddr"], seg.data())

    for base, size in ((STACK_BASE, STACK_SIZE), (HEAP_BASE, HEAP_SIZE),
                       (TLS_BASE, TLS_SIZE), (POOL_BASE, POOL_SIZE),
                       (DATA_BASE, PAGE), (OBJ_BASE, PAGE), (SCRATCH_BASE, PAGE),
                       (FRAME_BASE, ((FRAME_BYTES + PAGE - 1) // PAGE) * PAGE)):
        cpu.mem_map(base, size, UC_PROT_ALL)

    cpu.mem_write(DATA_BASE, b"\x00" * FD_SHARED_BYTES)
    cpu.mem_write(OBJ_BASE, b"\x00" * OWNER_BYTES)
    return cpu, elf


def resolve(cpu, elf, stubs):
    by_name = dict(stubs.addr)
    dynsym = elf.get_section_by_name(".dynsym")
    patched, missing = 0, set()
    for sec in elf.iter_sections():
        if sec.header.sh_type != "SHT_REL":
            continue
        for rel in sec.iter_relocations():
            t, off = rel["r_info_type"], LIB_BASE + rel["r_offset"]
            if t == R_ARM_RELATIVE:
                v = struct.unpack("<I", cpu.mem_read(off, 4))[0]
                cpu.mem_write(off, struct.pack("<I", (v + LIB_BASE) & 0xFFFFFFFF))
            elif t == R_ARM_TLS_DTPMOD32:
                cpu.mem_write(off, struct.pack("<I", 1))
            elif t in (R_ARM_GLOB_DAT, R_ARM_JUMP_SLOT, R_ARM_ABS32):
                name = dynsym.get_symbol(rel["r_info_sym"]).name
                addr = by_name.get(name)
                if addr is None:
                    missing.add(name)
                    continue
                cpu.mem_write(off, struct.pack("<I", addr))
                patched += 1
    return patched, missing


LIBRARY_OF = {
    "stock_face": "/usr/lib/libcapture-fw-prod.so",
    "stock_find": "/usr/lib/libcapture-fw-prod.so",
    "stock_scan": "/usr/lib/libcapture-fw-prod.so",
    "meter_luma": "/usr/lib/libcapture-fw-prod.so",
    "meter_chroma": "/usr/lib/libcapture-fw-prod.so",
    "enroll": "/usr/lib/libcapture-fw-prod.so",
    "stock_eye": "/usr/lib/libface.so",
    "ui_get": "/usr/apps/com.samsung.di-camera-app/bin/di-camera-app",
}


def build(so):
    cpu, elf = load(so)
    cam = Camera(cpu)
    stubs = Stubs(cpu)

    for name, fn in (("clock_gettime", cam.clock_gettime), ("open", cam.open),
                     ("read", cam.read), ("close", cam.close),
                     ("getpid", cam.getpid), ("snprintf", cam.snprintf),
                     ("readlink", cam.readlink), ("strcmp", cam.strcmp),
                     ("lroundf", cam.lroundf)):
        stubs.cell(fn, name)
    for name, fn in (("stock_find", cam.stock_find), ("stock_scan", cam.stock_scan),
                     ("enroll", cam.enroll), ("ui_get", cam.ui_get),
                     ("meter_luma", cam.meter), ("meter_chroma", cam.meter),
                     ("stock_eye", cam.meter)):
        stubs.cell(fn, name)

    bump = [HEAP_BASE]

    def calloc(uc):
        n = (uc.reg_read(UC_ARM_REG_R0) * uc.reg_read(UC_ARM_REG_R1) + 15) & ~15
        a = bump[0]
        if a + n > HEAP_BASE + HEAP_SIZE:
            uc.reg_write(UC_ARM_REG_R0, 0)
            return
        bump[0] += n
        uc.mem_write(a, b"\x00" * n)
        uc.reg_write(UC_ARM_REG_R0, a)

    def free(uc):
        uc.reg_write(UC_ARM_REG_R0, 0)

    def tls_get_addr(uc):
        index = uc.reg_read(UC_ARM_REG_R0)
        _module, offset = struct.unpack("<II", uc.mem_read(index, 8))
        if offset + 4 > TLS_SIZE:
            raise RuntimeError("TLS offset 0x%x outside the block" % offset)
        uc.reg_write(UC_ARM_REG_R0, TLS_BASE + offset)

    stubs.cell(calloc, "calloc")
    stubs.cell(free, "free")
    stubs.cell(tls_get_addr, "__tls_get_addr")

    aliases = {FACE: "stock_face", FIND: "stock_find", SCAN: "stock_scan",
               ENROLL: "enroll", LUMA: "meter_luma", CHROMA: "meter_chroma",
               UI_GET: "ui_get", EYE_DETECT: "stock_eye"}

    def dlsym(uc):
        name = cstr(uc, uc.reg_read(UC_ARM_REG_R1))
        cam.dlsym_requests.append(name)
        target = aliases.get(name)
        if target is None or target in cam.drop:
            uc.reg_write(UC_ARM_REG_R0, 0)
            return
        uc.reg_write(UC_ARM_REG_R0, stubs.addr[target])

    pool = [POOL_BASE]

    def dladdr(uc):
        addr, info = uc.reg_read(UC_ARM_REG_R0), uc.reg_read(UC_ARM_REG_R1)
        name = next((n for n, a in stubs.addr.items() if a == addr), None)
        path = LIBRARY_OF.get(name)
        if path is None:
            uc.reg_write(UC_ARM_REG_R0, 0)
            return
        blob = path.encode() + b"\x00"
        cpu.mem_write(pool[0], blob)
        cpu.mem_write(info, struct.pack("<IIII", pool[0], 0, pool[0], addr))
        pool[0] += (len(blob) + 15) & ~15
        uc.reg_write(UC_ARM_REG_R0, 1)

    stubs.cell(dlsym, "dlsym")
    stubs.cell(dladdr, "dladdr")

    exports = {s.name: s["st_value"] for s in elf.get_section_by_name(".dynsym").iter_symbols()
               if s["st_shndx"] != "SHN_UNDEF" and s.name}
    for required in (FACE, FIND, SCAN):
        if required not in exports:
            raise SystemExit("missing required export: " + required)

    # The stock detector is modelled by ARM thunks so the two overridden SDIC
    # symbols really get called from inside it, exactly as on the camera.
    code = bytearray(thunks_gen.CODE)
    struct.pack_into("<I", code, thunks_gen.SLOT_FIND, LIB_BASE + exports[FIND])
    struct.pack_into("<I", code, thunks_gen.SLOT_SCAN, LIB_BASE + exports[SCAN])
    struct.pack_into("<I", code, thunks_gen.SLOT_WRITE,
                     stubs.cell(cam.write_result, "write_result"))
    struct.pack_into("<I", code, thunks_gen.SLOT_SCRATCH, SCRATCH_BASE)
    cpu.mem_write(THUNK_CODE, bytes(code))
    stubs.addr["stock_face"] = THUNK_CODE + thunks_gen.CAMERA_FACE_OFF
    stubs.addr["stock_find"] = THUNK_CODE + thunks_gen.STOCK_FIND_OFF

    # The two thunks stand in for stock entry points, so count them at their
    # first instruction rather than at a Python cell.
    cpu.hook_add(UC_HOOK_CODE,
                 lambda uc, a, s, u: cam.enter("stock_face"),
                 begin=THUNK_CODE + thunks_gen.CAMERA_FACE_OFF,
                 end=THUNK_CODE + thunks_gen.CAMERA_FACE_OFF)
    cpu.hook_add(UC_HOOK_CODE,
                 lambda uc, a, s, u: cam.enter("stock_find"),
                 begin=THUNK_CODE + thunks_gen.STOCK_FIND_OFF,
                 end=THUNK_CODE + thunks_gen.STOCK_FIND_OFF)

    patched, missing = resolve(cpu, elf, stubs)
    return cpu, cam, stubs, exports, patched, missing


ALLOWED = []


def audit_writes(cpu):
    """Report every store outside the regions the library may legally touch."""
    violations = []

    def hook(uc, access, address, size, value, _user):
        for lo, hi, label in ALLOWED:
            if lo <= address and address + size <= hi:
                return
        violations.append((address, size, value))

    cpu.hook_add(UC_HOOK_MEM_WRITE, hook)
    return violations


def scenarios(manifest):
    """Frame, gate state and the SDIC traffic each case has to produce."""
    cases = [
        # name, fixture, face_mode, drop, notes
        ("gate closed, portrait frame", "face", 0, set()),
        ("gate open, one face", "face", 1, set()),
        ("gate open, two faces", "two_faces", 1, set()),
        ("gate open, face too small", "face_small", 1, set()),
        ("gate open, empty frame", "blank", 1, set()),
    ]
    for name, fixture, face_mode, drop in cases:
        boxes = manifest[fixture]["boxes"] if face_mode else []
        expected = len(boxes) * NATIVE_CLUSTER_SUPPORT
        yield {
            "name": name, "fixture": fixture, "face_mode": face_mode, "drop": drop,
            "boxes": boxes,
            "enroll": expected,
            "allows_face": face_mode != 0,
        }


def invoke(cpu, exports, entry, args=()):
    """Call an exported symbol and stop at the sentinel return address."""
    cpu.reg_write(UC_ARM_REG_SP, STACK_TOP - 0x400)
    cpu.reg_write(UC_ARM_REG_LR, STOP)
    for reg, val in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                         UC_ARM_REG_R3, UC_ARM_REG_R4), args):
        cpu.reg_write(reg, val)
    try:
        cpu.emu_start(LIB_BASE + exports[entry], STOP, count=40_000_000)
    except UcError as exc:
        return ("fault", str(exc))
    if cpu.reg_read(UC_ARM_REG_PC) != STOP:
        return ("ran-away", hex(cpu.reg_read(UC_ARM_REG_PC)))
    return s32(cpu.reg_read(UC_ARM_REG_R0))


def main():
    if not __debug__:
        raise SystemExit("Run Python with assertions enabled.")
    so = Path(sys.argv[1])
    manifest_path = FIXTURES / "manifest.json"
    if not manifest_path.exists():
        raise SystemExit(f"{manifest_path} is missing: run fixtures/build.py first")
    manifest = json.loads(manifest_path.read_text())
    absent = [name for name in manifest if not (FIXTURES / f"{name}.nv12").exists()]
    if absent:
        raise SystemExit(f"missing fixtures {absent}: run fixtures/build.py")
    frames = {name: (FIXTURES / f"{name}.nv12").read_bytes() for name in manifest}

    cpu, cam, stubs, exports, patched, missing = build(so)

    lib_lo = LIB_BASE
    lib_hi = LIB_BASE + 0x00100000
    global ALLOWED
    ALLOWED = [
        (lib_lo, lib_hi, "library image"),
        (STACK_BASE, STACK_TOP, "stack"),
        (HEAP_BASE, HEAP_BASE + HEAP_SIZE, "heap"),
        (TLS_BASE, TLS_BASE + TLS_SIZE, "tls"),
        (POOL_BASE, POOL_BASE + POOL_SIZE, "pool"),
        (DATA_BASE, DATA_BASE + FD_SHARED_BYTES, "private result block"),
        (OBJ_BASE, OBJ_BASE + OWNER_BYTES, "work owner"),
        (SCRATCH_BASE, SCRATCH_BASE + PAGE, "scan return scratch"),
        (THUNK_BASE, THUNK_BASE + PAGE * 2, "thunks"),
    ]
    violations = audit_writes(cpu)

    cpu.mem_write(OBJ_BASE + FD_RESULT_PTR, struct.pack("<I", DATA_BASE))
    cpu.mem_write(OBJ_BASE + FD_HISTORY, b"\x00" * FD_RESULT_BYTES)

    print(f"loaded {so.name} ({so.stat().st_size} B)  relocs={patched}  "
          f"unresolved={sorted(missing) or 'none'}")
    print("exports ok:", [n.split('E')[0][:24] for n in (FACE, FIND, SCAN)])
    if missing:
        return 1

    def call(entry, *args):
        return invoke(cpu, exports, entry, args)

    failures = []
    for case in scenarios(manifest):
        cam.face_mode = case["face_mode"]
        cam.af_mode = 0
        cam.face_count = 1
        cam.has_eye = 1
        cam.drop = case["drop"]
        cam.enrolled = []
        cpu.mem_write(FRAME_BASE, frames[case["fixture"]])
        cpu.mem_write(SCRATCH_BASE, bytes(8))
        before = dict(cam.calls)
        rc = call(FACE, OBJ_BASE, FRAME_BASE, FD_WIDTH, FD_HEIGHT, 0)

        delta = {k: cam.calls[k] - before[k] for k in cam.calls}
        passes = struct.unpack("<2i", bytes(cpu.mem_read(SCRATCH_BASE, 8)))
        wanted = [tuple(b[k] for k in ("x", "y", "w", "h")) for b in case["boxes"]]
        print(f"\n[{case['name']}] rc={rc}  fixture={case['fixture']}")
        print(f"   calls={delta}")
        print(f"   scan passes={passes}  enrolled {delta['enroll']} "
              f"({len({e[1:5] for e in cam.enrolled})} distinct)")
        for box in sorted({e[1:5] for e in cam.enrolled}):
            print(f"   box x={box[0]} y={box[1]} w={box[2]} h={box[3]}")

        problems = []
        if isinstance(rc, tuple):
            problems.append(f"returned {rc}")
        if delta["enroll"] != case["enroll"]:
            problems.append(f"enrolments {delta['enroll']}, expected {case['enroll']}")
        if case["allows_face"]:
            if delta["stock_scan"]:
                problems.append(f"stock scan ran {delta['stock_scan']}x inside our window")
            if passes[0] != case["enroll"]:
                problems.append(f"first scan pass returned {passes[0]}, "
                                f"expected {case['enroll']}")
            if passes[1] != 0:
                problems.append(f"second scan pass returned {passes[1]}, expected 0")
            want = [box for box in wanted for _ in range(NATIVE_CLUSTER_SUPPORT)]
            got = [e[1:5] for e in cam.enrolled]
            if got != want:
                problems.append(f"enrolled {got} != model {want}")
            if {e[5] for e in cam.enrolled} - {NATIVE_DETECTOR_SCORE}:
                problems.append(f"detector score {sorted({e[5] for e in cam.enrolled})}, "
                                f"expected {NATIVE_DETECTOR_SCORE}")
            if {e[0] for e in cam.enrolled} - {0}:
                problems.append(f"enrol slot {sorted({e[0] for e in cam.enrolled})}, expected 0")
        else:
            if delta["stock_scan"] != 2:
                problems.append(f"stock scan ran {delta['stock_scan']}x, expected 2")
            if passes != (0, 0):
                problems.append(f"scan passes {passes}, expected (0, 0)")
        for problem in problems:
            print(f"   FAIL {problem}")
            failures.append(f"{case['name']}: {problem}")
        if not problems:
            print("   ok")

    # The recall chain: FACE_CENTER looks at the whole 422x282 crop, and only if
    # that finds nothing does the next callback widen to the lower-centre
    # 270x180 window, which magnifies by 422/270. A face too small for the first
    # pass is therefore expected to appear on a later one.
    print("\n[recall chain, face too small for the centre pass]")
    cam.face_mode, cam.af_mode = 1, 0
    cam.drop = set()
    cpu.mem_write(FRAME_BASE, frames["face_small"])
    chain = []
    for attempt in range(4):
        cam.enrolled = []
        cpu.mem_write(SCRATCH_BASE, bytes(8))
        rc = call(FACE, OBJ_BASE, FRAME_BASE, FD_WIDTH, FD_HEIGHT, 0)
        boxes = sorted({e[1:5] for e in cam.enrolled})
        chain.append((rc, len(cam.enrolled), boxes))
        shown = " ".join(f"({b[0]},{b[1]},{b[2]},{b[3]})" for b in boxes) or "-"
        print(f"   call {attempt}: rc={rc} enrolled={len(cam.enrolled)} {shown}")

    # The chain costs three callbacks per weak frame: centre misses, zoom
    # proposes without enrolling, confirm commits. Nothing on the fourth, which
    # restarts the chain.
    cadence = [count > 0 for _, count, _ in chain]
    print(f"   cadence={cadence}")
    if cadence != [False, False, True, False]:
        failures.append(f"recall cadence {cadence}, expected [False, False, True, False]")
    committed = [box for _, count, boxes in chain if count for box in boxes]
    if not all(18 <= box[2] and 18 <= box[3] and box[0] >= 0 and box[1] >= 0
               and box[0] + box[2] <= FD_WIDTH and box[1] + box[3] <= FD_HEIGHT
               for box in committed):
        failures.append(f"recall committed a box outside the frame: {committed}")

    # Two paths that only exist when the stock library is missing. The cached
    # originals are thread-local and survive a call, so each probe needs its own
    # emulator: a fresh one resolves dlsym for the first time with nothing there.
    for entry, key, args, label in (
            (FIND, "stock_find", (FRAME_BASE, FD_WIDTH, FD_HEIGHT, 100, 100),
             "find without the stock symbol"),
            (SCAN, "stock_scan", (0, 0, 0, 0), "scan without the stock symbol")):
        fresh, probe, _, probe_exports, _, probe_missing = build(so)
        if probe_missing:
            failures.append(f"{label}: unresolved {sorted(probe_missing)}")
            continue
        probe.drop = {key}
        rc = invoke(fresh, probe_exports, entry, args)
        traffic = sum(probe.calls.values())
        state = "ok" if (rc == 0 and not traffic) else f"FAIL rc={rc} stock calls={traffic}"
        print(f"\n[{label}] rc={rc}  {state}")
        if state != "ok":
            failures.append(f"{label}: {state}")

    print("\nwrite audit:", "clean" if not violations else f"{len(violations)} violation(s)")
    for addr, size, value in violations[:10]:
        print(f"   store at 0x{addr:08x} size={size} value=0x{value:x}")
    if violations:
        failures.append(f"{len(violations)} out-of-bounds store(s)")

    print("\n" + ("PASS" if not failures else f"FAIL ({len(failures)})"))
    for line in failures:
        print("   " + line)
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Emulate Reframe's PW application with LUT coverage disabled.

Requires Unicorn 2. CP15 cache maintenance is skipped; stock_get and the ISP
sender are modelled. This is not a hardware or end-to-end color test.
"""
import argparse
from pathlib import Path
import struct
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_SP, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('p7', type=Path)
    args = parser.parse_args()
    p7 = args.p7.read_bytes()
    machine = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    machine.mem_map(0x80000000, 0xc00000)
    machine.mem_write(0x80000000, p7)
    machine.mem_map(0x81400000, 0x400000)
    machine.mem_map(0x85440000, 0x10000)
    machine.mem_map(0x10000000, 0x10000)
    machine.reg_write(UC_ARM_REG_SP, 0x1000f000)
    machine.reg_write(UC_ARM_REG_LR, 0x10000000)
    values = {0xda: 10, 0xdb: 0, 0xdc: 106, 0xdd: 97, 0xde: 107,
              0xdf: 14, 0xe0: 13, 0xe1: 10, 0xe2: 12}
    reads, sends = [], []

    def hook(uc, address, size, _):
        if address == 0x10000000:
            uc.emu_stop()
        elif address == 0x80063eb4:
            slot = uc.reg_read(UC_ARM_REG_R0)
            reads.append(slot)
            if slot not in values:
                raise ValueError(f'unexpected PW slot {slot:#x}')
            uc.reg_write(UC_ARM_REG_R0, values[slot])
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
        elif address == 0x800d69cc:
            uc.reg_write(UC_ARM_REG_R0, 0x8142ab20)
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
        elif address == 0x800d6afc:
            uc.reg_write(UC_ARM_REG_R0, 0)
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
        elif address == 0x800d6b20:
            ptr = uc.reg_read(UC_ARM_REG_R2)
            sends.append((uc.reg_read(UC_ARM_REG_R1), struct.unpack('<I', uc.mem_read(ptr, 4))[0]))
            uc.reg_write(UC_ARM_REG_R0, 0)
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
        elif size == 4 and address & 1 == 0:
            op = struct.unpack('<I', uc.mem_read(address, 4))[0]
            if op & 0x0f000010 == 0x0e000010:  # cache maintenance MCR/MRC
                uc.reg_write(UC_ARM_REG_PC, address + 4)

    machine.hook_add(UC_HOOK_CODE, hook)
    try:
        machine.emu_start(0x80051ab8, 0x10000000, count=10000)
    except Exception:
        print(f'emulation stopped at PC={machine.reg_read(UC_ARM_REG_PC):#x}')
        raise
    print('PW slot reads:', ' '.join(hex(x) for x in reads))
    print('ISP sends:', ' '.join(f'{key:#x}={value:#x}' for key, value in sends))
    if not all(slot in reads for slot in range(0xdc, 0xe3)):
        raise AssertionError('seven PW slots were not consumed')
    if not {0x130, 0x131, 0x132, 0x133, 0x10f, 0x110, 0x111} <= {key for key, _ in sends}:
        raise AssertionError('missing expected ISP variables')
    print('PASS: Reframe PW application reads seven slots with coverage disabled (modelled calls).')


if __name__ == '__main__':
    main()

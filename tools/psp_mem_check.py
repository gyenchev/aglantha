#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Report a PSP ELF's static footprint and enforce its memory budget."""
import struct
import sys


def cstr(data, off):
    end = data.find(b"\0", off)
    if end < 0:
        end = len(data)
    return data[off:end].decode("ascii", "replace")


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: psp_mem_check.py aglantha.elf BUDGET_KIB")
    path = sys.argv[1]
    budget_kib = int(sys.argv[2])
    data = open(path, "rb").read()
    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        raise SystemExit("%s: not a little-endian ELF32 file" % path)

    phoff = struct.unpack_from("<I", data, 28)[0]
    shoff = struct.unpack_from("<I", data, 32)[0]
    phentsize, phnum = struct.unpack_from("<HH", data, 42)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 46)

    total = 0
    end = 0
    for i in range(phnum):
        p_type, _, p_vaddr, _, _, p_memsz, _, _ = struct.unpack_from(
            "<8I", data, phoff + i * phentsize)
        if p_type == 1:  # PT_LOAD
            total += p_memsz
            if p_vaddr + p_memsz > end:
                end = p_vaddr + p_memsz

    sections = {}
    if shoff and shnum and shstrndx < shnum:
        str_off = shoff + shstrndx * shentsize + 16
        str_base = struct.unpack_from("<I", data, str_off)[0]
        for i in range(shnum):
            fields = struct.unpack_from(
                "<10I", data, shoff + i * shentsize)
            name = cstr(data, str_base + fields[0])
            if name in (".text", ".rodata", ".data", ".bss"):
                sections[name] = fields[5]

    budget = budget_kib * 1024
    left = budget - total
    detail = " ".join(
        "%s %u KiB" % (name[1:], sections[name] // 1024)
        for name in (".text", ".rodata", ".data", ".bss")
        if name in sections)
    print("psp memory: static %u KiB / %u KiB (end 0x%08x) · %s" %
          ((total + 1023) // 1024, budget_kib, end, detail))
    if total > budget:
        print("psp memory: static footprint exceeds budget by %u KiB; "
              "reclaim static data or update the budget deliberately" %
              ((total - budget + 1023) // 1024), file=sys.stderr)
        return 1
    print("psp memory: %u KiB headroom" % (left // 1024))
    return 0


if __name__ == "__main__":
    sys.exit(main())

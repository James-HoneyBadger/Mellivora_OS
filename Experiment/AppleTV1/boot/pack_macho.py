#!/usr/bin/env python3
"""Package the linked freestanding IA-32 probe as a static Mach-O executable."""
# SPDX-License-Identifier: GPL-3.0-only
import argparse
from pathlib import Path
import struct

PAGE = 4096
BASE = 0x100000
ELF_HEADER = struct.Struct("<16sHHIIIIIHHHHHH")
ELF_PROGRAM = struct.Struct("<IIIIIIII")
SEGMENT = struct.Struct("<II16s8I")
SECTION = struct.Struct("<16s16s9I")
THREAD = struct.Struct("<4I16I")
MH = struct.Struct("<7I")


def align(n):
    return (n + PAGE - 1) & ~(PAGE - 1)


def elf_segments(blob, handoff=False):
    limit = (18 if handoff else 1) * 1024 * 1024
    if len(blob) < ELF_HEADER.size:
        raise ValueError("truncated ELF header")
    ident, kind, cpu, version, entry, phoff, _, _, ehsize, phsize, phnum, *_ = (
        ELF_HEADER.unpack_from(blob))
    if (ident[:7] != b"\x7fELF\x01\x01\x01" or kind != 2 or cpu != 3 or
            version != 1 or ehsize != ELF_HEADER.size or
            phsize != ELF_PROGRAM.size or phnum != 2 or
            phoff < ehsize or phoff + phnum * phsize > len(blob)):
        raise ValueError("expected linked little-endian i386 ELF with two segments")
    segments = []
    file_spans = []
    for i in range(phnum):
        ptype, off, addr, phys, filesz, memsz, flags, palign = (
            ELF_PROGRAM.unpack_from(blob, phoff + i * phsize))
        if (ptype != 1 or addr != phys or addr % PAGE or off % PAGE or
                palign != PAGE or not filesz or filesz != memsz or
                off < phoff + phnum * phsize or off + filesz > len(blob) or
                filesz > limit):
            raise ValueError("invalid or non-file-backed probe load segment")
        if any(off < hi and lo < off + filesz for lo, hi in file_spans):
            raise ValueError("overlapping ELF file segments")
        file_spans.append((off, off + filesz))
        segments.append((addr, flags, blob[off:off + filesz]))
    (text_addr, text_flags, text), (data_addr, data_flags, data) = segments
    if (text_addr != BASE + PAGE or entry != text_addr or text_flags != 5 or
            data_addr != text_addr + align(len(text)) or data_flags != 6):
        raise ValueError("unexpected probe entry or segment placement")
    return entry, text, data_addr, data


def segment(name, section, vm, vm_size, fileoff, size, prot, sect_addr,
            sect_off, sect_size, sect_flags):
    return (SEGMENT.pack(1, SEGMENT.size + SECTION.size, name, vm, vm_size,
                         fileoff, size, prot, prot, 1, 0) +
            SECTION.pack(section, name, sect_addr, sect_size, sect_off,
                         12, 0, 0, sect_flags, 0, 0))


def build(elf, handoff=False):
    entry, text, data_addr, data = elf_segments(elf, handoff)
    text_size = PAGE + align(len(text))
    data_size = align(len(data))
    commands = (
        segment(b"__TEXT", b"__text", BASE, text_size, 0, text_size, 5,
                entry, PAGE, len(text), 0x400) +
        segment(b"__DATA", b"__data", data_addr, data_size, text_size, data_size,
                3, data_addr, text_size, len(data), 0))
    # LC_UNIXTHREAD / x86_THREAD_STATE32: EIP is register word 10.
    regs = [0] * 16
    regs[10] = entry
    commands += THREAD.pack(5, THREAD.size, 1, 16, *regs)
    header = MH.pack(0xFEEDFACE, 7, 3, 2, 3, len(commands), 1)
    prefix = (header + commands).ljust(PAGE, b"\0")
    return prefix + text.ljust(text_size - PAGE, b"\0") + data.ljust(data_size, b"\0")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--handoff", action="store_true", help="allow guarded embedded payloads")
    parser.add_argument("elf", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        if not args.elf.is_file() or args.elf.stat().st_size > (20 if args.handoff else 3) * 1024 * 1024:
            raise ValueError("expected a small regular ELF input")
        if args.output.is_symlink():
            raise ValueError("output must not be a symlink")
        if args.output.exists():
            if not args.output.is_file() or args.output.samefile(args.elf):
                raise ValueError("output must be a separate regular file")
        image = build(args.elf.read_bytes(), args.handoff)
        args.output.write_bytes(image)
    except (OSError, ValueError) as error:
        parser.exit(1, f"FAIL: {error}\n")
    print(f"static i386 Mach-O: {args.output} ({len(image)} bytes)")


if __name__ == "__main__":
    main()

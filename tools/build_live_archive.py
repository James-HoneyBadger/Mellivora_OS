#!/usr/bin/env python3
"""Build the file-level live archive (MVAR) that the live CD bootloader loads.

The archive is a manifest-first, file-level container consumed by the kernel's
live.inc: directories and files with absolute parent paths, then the file
bytes. It is deliberately NOT a disk image - the kernel formats the RAM root
and creates each file from these entries.

Layout (all integers little-endian):
  +0  b"MVAR"
  +4  entry count (u32)
  +8  CRC-32C over every byte from +12 to the end (u32)
  +12 entries; each is a 16-byte header then two NUL-terminated strings:
        parent_len:u8  name_len:u8  type:u8(0=dir,1=file)  rsvd:u8
        size:u32  rsvd:u32  data_off:u32
        parent path, NUL, basename, NUL
  file bytes follow the entries, each at its data_off.

Classification mirrors populate.py: programs/*.bin go to /bin, /games or
/Burrows (or the root); programs/*.hbl go to /lib.
"""

import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)

from populate import BURROWS_PROGRAMS, GAME_PROGRAMS, installs_at_root  # noqa: E402

MAGIC = b"MVAR"


def crc32c(data: bytes) -> int:
    poly = 0x82F63B78
    crc = 0xFFFFFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ poly if crc & 1 else crc >> 1
    return crc ^ 0xFFFFFFFF


def classify(name: str) -> str:
    """Return the parent directory a program binary belongs in."""
    if installs_at_root(name):
        return "/"
    if name in BURROWS_PROGRAMS:
        return "/Burrows"
    if name in GAME_PROGRAMS:
        return "/games"
    return "/bin"


def build(programs_dir: str, out_path: str) -> None:
    entries = []      # list of (parent, name, type, data_bytes)
    blobs = []        # file data in entry order

    # Directories first, so the kernel creates them before their children.
    for d in ("bin", "games", "Burrows", "lib", "boot"):
        entries.append(("/", d, 0, b""))

    def add_file(parent: str, name: str, data: bytes) -> None:
        entries.append((parent, name, 1, data))

    # Programs (flat .bin files at the top of programs/).
    names = sorted(
        f[:-4] for f in os.listdir(programs_dir)
        if f.endswith(".bin") and os.path.isfile(os.path.join(programs_dir, f))
    )
    for name in names:
        parent = classify(name)
        path = os.path.join(programs_dir, name + ".bin")
        with open(path, "rb") as f:
            add_file(parent, name, f.read())

    # Shared libraries.
    for f in sorted(os.listdir(programs_dir)):
        if f.endswith(".hbl"):
            path = os.path.join(programs_dir, f)
            if os.path.isfile(path):
                with open(path, "rb") as fh:
                    add_file("/lib", f, fh.read())

    # Boot components the native installer writes to the target disk as
    # separate pieces: stage 1 (the boot sector), stage 2 (the loader) and the
    # kernel image itself. The installer installs each file individually, so it
    # reads them from the archive - never from the running kernel's memory,
    # whose data section has been modified since load.
    for src, name in (("boot.bin", "stage1.bin"), ("stage2.bin", "stage2.bin"),
                      ("kernel.bin", "kernel.bin")):
        path = os.path.join(ROOT, src)
        with open(path, "rb") as f:
            data = f.read()
        expected = {"stage1.bin": 512, "stage2.bin": 16384}.get(name)
        if not data or (expected is not None and len(data) != expected):
            raise ValueError(f"invalid required boot component {path}: {len(data)} bytes")
        add_file("/boot", name, data)

    # Serialize entries, computing data offsets as we go. Entry header layout
    # must match kernel/live.inc: parent_len:u8, name_len:u8, type:u8, rsvd:u8,
    # size:u32, reserved:u32, data_off:u32.
    header_size = 12 + sum(
        16 + len(parent.encode()) + 1 + len(name.encode()) + 1
        for parent, name, _t, _d in entries
    )
    body = bytearray()
    serialized_entries = []
    for parent, name, etype, data in entries:
        if etype == 1:
            data_off = header_size + len(body)
            data_off = (data_off + 3) & ~3
            body.extend(b"\x00" * (data_off - header_size - len(body)))
            blob_off = data_off
            body.extend(data)
        else:
            blob_off = 0
        serialized_entries.append(
            (parent, name, etype, len(data) if etype == 1 else 0, blob_off))

    out = bytearray()
    out += MAGIC
    out += struct.pack("<I", len(serialized_entries))
    out += b"\x00\x00\x00\x00"          # CRC placeholder
    for parent, name, etype, size, off in serialized_entries:
        pb = parent.encode()
        nb = name.encode()
        out += struct.pack("<BBBBIII", len(pb), len(nb), etype, 0, size, 0, off)
        out += pb + b"\x00"
        out += nb + b"\x00"
    out += body
    crc = crc32c(bytes(out[12:]))
    out[8:12] = struct.pack("<I", crc)

    with open(out_path, "wb") as f:
        f.write(out)

    files = sum(1 for e in entries if e[2] == 1)
    dirs = sum(1 for e in entries if e[2] == 0)
    print(f"live archive: {files} files, {dirs} dirs, {len(out)} bytes "
          f"(crc32c {crc:08x})")


def main() -> int:
    if len(sys.argv) < 2:
        print(f"Usage: {sys.argv[0]} OUTPUT [PROGRAMS_DIR]")
        return 1
    out = sys.argv[1]
    progs = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "programs")
    if not os.path.isdir(progs):
        print(f"programs directory not found: {progs}")
        return 1
    build(progs, out)
    return 0


if __name__ == "__main__":
    sys.exit(main())

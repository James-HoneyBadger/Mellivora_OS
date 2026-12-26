#!/usr/bin/env python3
"""Read-only checks for existing Mellivora live payloads, not a boot builder."""
import argparse
import hashlib
from pathlib import Path
import struct
import sys

KERNEL_MAX = 4 * 1024 * 1024
ARCHIVE_MAX = 12 * 1024 * 1024
ENTRY = struct.Struct("<BBBBIII")


def crc32c(data):
    table = []
    for byte in range(256):
        value = byte
        for _ in range(8):
            value = (value >> 1) ^ (0x82F63B78 if value & 1 else 0)
        table.append(value)
    crc = 0xFFFFFFFF
    for byte in data:
        crc = (crc >> 8) ^ table[(crc ^ byte) & 0xFF]
    return crc ^ 0xFFFFFFFF


def read_regular(path, limit):
    path = Path(path)
    if not path.is_file():
        raise ValueError(f"{path}: expected a regular file")
    if not 0 < path.stat().st_size <= limit:
        raise ValueError(f"{path}: empty file or exceeds {limit} bytes")
    with path.open("rb") as file:
        data = file.read(limit + 1)
    if not 0 < len(data) <= limit:
        raise ValueError(f"{path}: empty file or exceeds {limit} bytes")
    return data


def validate(kernel, archive):
    if not 0 < len(kernel) <= KERNEL_MAX:
        raise ValueError("kernel exceeds live image window or is empty")
    if not 12 <= len(archive) <= ARCHIVE_MAX or archive[:4] != b"MVAR":
        raise ValueError("invalid MVAR header or size")
    count, expected_crc = struct.unpack_from("<II", archive, 4)
    if not 1 <= count <= 4096:
        raise ValueError("invalid MVAR entry count")
    if crc32c(archive[12:]) != expected_crc:
        raise ValueError("MVAR CRC-32C mismatch")

    pos = 12
    spans = []
    embedded = []
    for _ in range(count):
        if pos + ENTRY.size > len(archive):
            raise ValueError("truncated MVAR entry")
        plen, nlen, kind, reserved, size, reserved2, off = ENTRY.unpack_from(archive, pos)
        pos += ENTRY.size
        end = pos + plen + nlen + 2
        if (not plen or not nlen or end > len(archive)
                or archive[pos + plen] != 0 or archive[end - 1] != 0):
            raise ValueError("invalid MVAR entry strings")
        parent = archive[pos:pos + plen]
        name = archive[pos + plen + 1:end - 1]
        pos = end
        if reserved or reserved2 or kind not in (0, 1):
            raise ValueError("invalid MVAR entry type or reserved fields")
        if kind == 0:
            if size or off:
                raise ValueError("invalid MVAR directory data")
        else:
            if off > len(archive) or size > len(archive) - off:
                raise ValueError("MVAR file outside archive")
            spans.append((off, size))
            if (parent, name) == (b"/boot", b"kernel.bin"):
                embedded.append((off, size))

    if any(off < pos for off, _ in spans):
        raise ValueError("MVAR file overlaps manifest")
    if (len(embedded) != 1 or embedded[0][1] != len(kernel)
            or archive[embedded[0][0]:embedded[0][0] + embedded[0][1]] != kernel):
        raise ValueError("MVAR must contain exactly one matching /boot/kernel.bin")
    return count


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernel", type=Path)
    parser.add_argument("archive", type=Path)
    args = parser.parse_args(argv)
    try:
        kernel = read_regular(args.kernel, KERNEL_MAX)
        archive = read_regular(args.archive, ARCHIVE_MAX)
        count = validate(kernel, archive)
    except (OSError, ValueError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    for name, data in (("kernel", kernel), ("archive", archive)):
        print(f"{name}: {len(data)} bytes, SHA-256 {hashlib.sha256(data).hexdigest()}")
    print(f"PASS: payload preflight ({count} MVAR entries); not a boot test")
    return 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Prepare verified guarded Mellivora payloads in the experiment build directory."""
# SPDX-License-Identifier: GPL-3.0-only
import argparse
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import preflight

GUARD = b"\xeb\x08MVATV1G2"


def prepare(kernel, archive, out):
    if not kernel.startswith((GUARD, b"\xeb\x08MVATV1G1")):
        raise ValueError("kernel must be built with ATV1_HANDOFF_PROBE=1")
    preflight.validate(kernel, archive)
    out.mkdir(parents=True, exist_ok=True)
    for name, data in (
        ("kernel.payload", kernel),
        ("archive.payload", archive),
        ("payload.crc", struct.pack("<II", preflight.crc32c(kernel),
                                    preflight.crc32c(archive))),
    ):
        path = out / name
        if path.is_symlink() or (path.exists() and not path.is_file()):
            raise ValueError(f"invalid build output: {path}")
        path.write_bytes(data)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("kernel", type=Path)
    p.add_argument("archive", type=Path)
    p.add_argument("build", type=Path)
    a = p.parse_args()
    try:
        prepare(preflight.read_regular(a.kernel, preflight.KERNEL_MAX),
                preflight.read_regular(a.archive, preflight.ARCHIVE_MAX), a.build)
    except (OSError, ValueError) as error:
        p.exit(1, f"FAIL: {error}\n")
    print("PASS: guarded kernel and matching live archive staged")


if __name__ == "__main__":
    main()

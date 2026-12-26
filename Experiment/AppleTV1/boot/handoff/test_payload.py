# SPDX-License-Identifier: GPL-3.0-only
import struct
import tempfile
import unittest
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import prepare_payload as prep


def fixture(kernel):
    parent, name = b"/boot", b"kernel.bin"
    strings = parent + b"\0" + name + b"\0"
    offset = 12 + 16 + len(strings)
    body = struct.pack("<BBBBIII", len(parent), len(name), 1, 0,
                       len(kernel), 0, offset) + strings + kernel
    return b"MVAR" + struct.pack("<II", 1, prep.preflight.crc32c(body)) + body


class PayloadTests(unittest.TestCase):
    def test_guarded_payload(self):
        kernel = prep.GUARD + b"synthetic fixture -- not a bootable kernel"
        archive = fixture(kernel)
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            prep.prepare(kernel, archive, out)
            self.assertEqual((out / "kernel.payload").read_bytes(), kernel)
            self.assertEqual((out / "archive.payload").read_bytes(), archive)
            self.assertEqual((out / "payload.crc").read_bytes(), struct.pack(
                "<II", prep.preflight.crc32c(kernel), prep.preflight.crc32c(archive)))

    def test_ordinary_kernel_refused(self):
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaisesRegex(ValueError, "ATV1_HANDOFF_PROBE"):
                prep.prepare(b"ordinary BIOS kernel", fixture(b"ordinary BIOS kernel"), Path(tmp))

    def test_archive_mismatch(self):
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaisesRegex(ValueError, "matching"):
                prep.prepare(prep.GUARD + b"other", fixture(prep.GUARD + b"test"), Path(tmp))

    def test_archive_corruption(self):
        kernel = prep.GUARD + b"fixture"
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaisesRegex(ValueError, "CRC"):
                prep.prepare(kernel, fixture(kernel)[:-1] + b"x", Path(tmp))


if __name__ == "__main__":
    unittest.main()

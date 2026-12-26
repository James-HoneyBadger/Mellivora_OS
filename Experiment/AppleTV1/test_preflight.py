import struct
import tempfile
import unittest
from pathlib import Path

import preflight


def fixture(kernel=b"test kernel", offset_adjust=0):
    parent, name = b"/boot", b"kernel.bin"
    strings = parent + b"\x00" + name + b"\x00"
    off = 12 + preflight.ENTRY.size + len(strings)
    body = preflight.ENTRY.pack(len(parent), len(name), 1, 0,
                                len(kernel), 0, off + offset_adjust)
    body += strings + kernel
    return b"MVAR" + struct.pack("<II", 1, preflight.crc32c(body)) + body


class PreflightTests(unittest.TestCase):
    def test_crc_known_vector(self):
        self.assertEqual(preflight.crc32c(b"123456789"), 0xE3069283)

    def test_matching_payload(self):
        self.assertEqual(preflight.validate(b"test kernel", fixture()), 1)

    def test_wrong_kernel(self):
        with self.assertRaisesRegex(ValueError, "matching"):
            preflight.validate(b"other kernel", fixture())

    def test_corrupt_archive(self):
        with self.assertRaisesRegex(ValueError, "CRC"):
            preflight.validate(b"test kernel", fixture()[:-1] + b"x")

    def test_manifest_overlap(self):
        with self.assertRaisesRegex(ValueError, "overlaps"):
            preflight.validate(b"test kernel", fixture(offset_adjust=-1))

    def test_out_of_bounds(self):
        with self.assertRaisesRegex(ValueError, "outside"):
            preflight.validate(b"test kernel", fixture(offset_adjust=1))

    def test_bad_header(self):
        with self.assertRaisesRegex(ValueError, "header"):
            preflight.validate(b"test kernel", b"bad")

    def test_kernel_size(self):
        with self.assertRaisesRegex(ValueError, "window"):
            preflight.validate(b"x" * (preflight.KERNEL_MAX + 1), fixture())

    def test_file_limits(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "payload"
            path.write_bytes(b"abcd")
            self.assertEqual(preflight.read_regular(path, 4), b"abcd")
            with self.assertRaises(ValueError):
                preflight.read_regular(path, 3)
            with self.assertRaises(ValueError):
                preflight.read_regular(Path(directory), 4)


if __name__ == "__main__":
    unittest.main()

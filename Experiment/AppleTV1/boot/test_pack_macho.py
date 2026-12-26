# SPDX-License-Identifier: GPL-3.0-only
import plistlib
from pathlib import Path
import struct
import unittest

import pack_macho as pack

ROOT = Path(__file__).resolve().parent


class MachoTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.elf = (ROOT / "build/probe.elf").read_bytes()
        cls.macho = (ROOT / "build/mach_kernel").read_bytes()

    def test_header_and_commands(self):
        magic, cpu, subtype, kind, count, command_bytes, flags = struct.unpack_from(
            "<7I", self.macho)
        self.assertEqual((magic, cpu, subtype, kind, count, flags),
                         (0xFEEDFACE, 7, 3, 2, 3, 1))
        pos = 28
        segments = []
        for name in (b"__TEXT", b"__DATA"):
            cmd, length, label, vm, memsz, off, size, maxprot, prot, nsects, _ = (
                struct.unpack_from("<II16s8I", self.macho, pos))
            self.assertEqual((cmd, length, label.rstrip(b"\0"), nsects),
                             (1, 124, name, 1))
            self.assertEqual((vm % 4096, memsz % 4096, off % 4096), (0, 0, 0))
            self.assertEqual(memsz, size)
            self.assertLessEqual(off + size, len(self.macho))
            self.assertEqual(maxprot, prot)
            sec = struct.unpack_from("<16s16s9I", self.macho, pos + 56)
            self.assertEqual(sec[1].rstrip(b"\0"), name)
            section_addr, section_size, section_off = sec[2:5]
            self.assertEqual(section_addr - vm, section_off - off)
            self.assertLessEqual(section_off + section_size, off + size)
            segments.append((vm, size, off, prot, section_off, section_size))
            pos += length
        text, data = segments
        self.assertEqual(text[0], 0x100000)
        self.assertEqual(text[2:5], (0, 5, 4096))
        self.assertEqual(data[0], text[0] + text[1])
        self.assertEqual(data[2], text[1])
        self.assertEqual(data[3], 3)
        self.assertEqual(data[2] + data[1], len(self.macho))
        words = struct.unpack_from("<20I", self.macho, pos)
        self.assertEqual(words[:4], (5, 80, 1, 16))
        self.assertEqual(words[14], 0x101000) # x86 EIP
        self.assertEqual(pos + 80, 28 + command_bytes)

    def test_exact_payload_and_determinism(self):
        entry, text, addr, data = pack.elf_segments(self.elf)
        self.assertEqual(entry, 0x101000)
        self.assertEqual(self.macho[4096:4096 + len(text)], text)
        off = addr - 0x100000
        self.assertEqual(self.macho[off:off + len(data)], data)
        self.assertEqual(pack.build(self.elf), self.macho)

    def invalid(self, offset, value):
        blob = bytearray(self.elf)
        struct.pack_into("<I", blob, offset, value)
        with self.assertRaises(ValueError):
            pack.build(blob)

    def test_bad_header(self):
        with self.assertRaises(ValueError):
            pack.build(b"bad")
        self.invalid(24, 0x100000) # wrong entry
        self.invalid(28, len(self.elf)) # invalid phoff

    def test_bad_segment(self):
        phoff = struct.unpack_from("<I", self.elf, 28)[0]
        self.invalid(phoff + 20, 0x70000) # unexpected unbacked BSS
        self.invalid(phoff + 24, 7) # RX must not be writable
        self.invalid(phoff + 32 + 8, 0x101000) # wrong data address
        text_offset = struct.unpack_from("<I", self.elf, phoff + 4)[0]
        self.invalid(phoff + 32 + 4, text_offset) # overlapping file segments

    def test_plist(self):
        config = plistlib.loads((ROOT / "com.apple.Boot.plist").read_bytes())
        self.assertEqual(config["Kernel"], "mach_kernel")
        self.assertEqual(config["Kernel Flags"], "-v")


if __name__ == "__main__":
    unittest.main()

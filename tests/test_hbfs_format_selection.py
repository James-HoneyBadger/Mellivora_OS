#!/usr/bin/env python3
"""An image builder must never silently replace an existing filesystem format."""
import hashlib
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import populate


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


class FormatSelectionTest(unittest.TestCase):
    def make_image(self, directory, version):
        path = Path(directory) / "disk.img"
        with path.open("wb") as stream:
            stream.truncate(16 * 1024 * 1024)
        fs = populate.FSImage(str(path), version=version)
        fs.add_file("keep.txt", b"must survive")
        fs.finalize()
        return path

    def test_explicit_cross_format_request_refuses_without_writing(self):
        for original, requested in ((3, 4), (4, 3)):
            with self.subTest(original=original), tempfile.TemporaryDirectory() as directory:
                path = self.make_image(directory, original)
                before = digest(path)
                with self.assertRaisesRegex(SystemExit, "format"):
                    populate.FSImage(str(path), version=requested)
                self.assertEqual(digest(path), before)

    def test_unspecified_format_preserves_existing_volume(self):
        for version in (3, 4):
            with self.subTest(version=version), tempfile.TemporaryDirectory() as directory:
                path = self.make_image(directory, version)
                before = digest(path)
                fs = populate.FSImage(str(path))
                try:
                    self.assertEqual(fs.version, version)
                    self.assertTrue(fs.preserve_mode)
                finally:
                    fs.img.close()
                self.assertEqual(digest(path), before)

    def test_unknown_nonzero_superblock_is_not_reformatted(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "unknown.img"
            with path.open("wb") as stream:
                stream.truncate(16 * 1024 * 1024)
                stream.seek(populate.HBFS_SUPERBLOCK_LBA * 512)
                stream.write(b"BAD!")
            before = digest(path)
            with self.assertRaisesRegex(SystemExit, "format"):
                populate.FSImage(str(path), version=4)
            self.assertEqual(digest(path), before)


if __name__ == "__main__":
    unittest.main()

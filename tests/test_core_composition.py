import sys
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
from check_core_composition import expand,UTIL_HEADER

class TestComposition(unittest.TestCase):
    def setUp(self):
        self.tmp=TemporaryDirectory()
        self.root=Path(self.tmp.name)
        (self.root/"kernel").mkdir()
        self.p=self.root/"kernel/syscall.inc"
        (self.root/"kernel/a.inc").write_bytes(b"a:\r\n")
        (self.root/"kernel/b.inc").write_bytes(b"b:\n")
    def tearDown(self): self.tmp.cleanup()
    def check(self,raw):
        self.p.write_bytes(raw)
        return expand(self.root,"kernel/syscall.inc",("a","b"))
    def test_preserve(self):
        self.assertEqual(self.check(b"prefix\r\n%include \"kernel/a.inc\"\nmid\n%include \"kernel/b.inc\"\ntail"),b"prefix\r\na:\r\nmid\nb:\ntail")
    def test_duplicate(self):
        with self.assertRaises(ValueError): self.check(b'%include "kernel/a.inc"\n%include "kernel/a.inc"\n')
    def test_order(self):
        with self.assertRaises(ValueError): self.check(b'%include "kernel/b.inc"\n%include "kernel/a.inc"\n')
    def test_missing(self):
        with self.assertRaises(ValueError): self.check(b'%include "kernel/a.inc"\n')
    def test_traversal(self):
        with self.assertRaises(ValueError): self.check(b'%include "kernel/../a.inc"\n')
    def test_missing_file(self):
        (self.root/"kernel/b.inc").unlink()
        with self.assertRaises(OSError): self.check(b'%include "kernel/a.inc"\n%include "kernel/b.inc"\n')
    def test_extra_bytes_visible(self):
        self.assertNotEqual(self.check(b'%include "kernel/a.inc"\n%include "kernel/b.inc"\nextra'),b"a:\r\nb:\n")
    def test_util_header(self):
        p=self.root/"kernel/util.inc"
        p.write_bytes(UTIL_HEADER+b'%include "kernel/a.inc"\n')
        self.assertEqual(expand(self.root,"kernel/util.inc",("a",)),b"a:\r\n")
if __name__=="__main__": unittest.main()

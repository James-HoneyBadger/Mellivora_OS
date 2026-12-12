#!/usr/bin/env python3
"""Wrap a live optical ISO in a legacy BIOS USB-HDD image (512-byte sectors)."""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ISO_OFFSET = 256 * 512


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--iso', required=True, type=Path)
    p.add_argument('--out', required=True, type=Path)
    a = p.parse_args()
    iso = a.iso.read_bytes()
    if iso[32768:32775] != b'\x01CD001\x01' or len(iso) % 2048:
        raise SystemExit('Not a sector-aligned ISO9660 image')
    if a.out.resolve() == a.iso.resolve() or a.out.exists():
        raise SystemExit('Output must be a new regular image file')
    with tempfile.TemporaryDirectory() as t:
        t = Path(t)
        for name, args in [('usb_stage1', []), ('liveboot', ['-DUSB_LIVE=1'])]:
            subprocess.run(['nasm','-f','bin',*args,'-o',str(t/(name+'.bin')),str(ROOT/'install/boot'/(name+'.asm'))],check=True)
        mbr = (t/'usb_stage1.bin').read_bytes()
        loader = (t/'liveboot.bin').read_bytes()
        if len(mbr) != 512 or mbr[-2:] != b'\x55\xaa' or len(loader) > 65536:
            raise SystemExit('Invalid bootstrap layout')
        image = (mbr + loader).ljust(ISO_OFFSET,b'\0') + iso
        with a.out.open('xb') as f:
            f.write(image)
        assert a.out.read_bytes()[ISO_OFFSET:] == iso
    print(f'{a.out}: {len(image)} bytes; SHA256 {hashlib.sha256(image).hexdigest()}')

if __name__ == '__main__':
    main()

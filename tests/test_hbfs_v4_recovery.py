#!/usr/bin/env python3
"""Boot a disposable v4 image and require recovery AND strict offline consistency."""
from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
import populate


def run(*args, env=None):
    result = subprocess.run(args, cwd=ROOT, env=env, text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            timeout=300)
    print(result.stdout, end="", flush=True)
    return result.returncode == 0


def main():
    with tempfile.TemporaryDirectory(prefix="hbfs-v4-recovery-") as directory:
        work = Path(directory)
        image = work / "v4.img"
        with image.open("wb") as stream:
            stream.truncate(256 * 1024 * 1024)
            for name, lba in (("boot.bin", 0), ("stage2.bin", 1), ("kernel.bin", 33)):
                stream.seek(lba * 512)
                stream.write((ROOT / name).read_bytes())
        env = dict(os.environ, HBFS_POPULATE_CACHE=str(work / "populate-cache"))
        if not run(sys.executable, str(ROOT / "populate.py"), str(image),
                   str(ROOT / "programs"), "--version", "4", env=env):
            return 1
        with image.open("rb") as stream:
            stream.seek(populate.HBFS_SUPERBLOCK_LBA * 512)
            magic, version = struct.unpack("<II", stream.read(8))
        if (magic, version) != (populate.HBFS4_MAGIC, 4):
            print("FAIL: not an HBFS v4 image", flush=True)
            return 1
        def fsck():
            return run(sys.executable, str(ROOT / "tools/fsck_hbfs.py"),
                       str(image), "--strict")
        def guest(*args):
            return run(sys.executable, str(ROOT / "tools/qemu_drive.py"),
                       str(image), *args, "--timeout", "90", "--wait", "30")
        print("=== Fresh v4 baseline ===", flush=True)
        if not fsck():
            return 1
        print("=== Boot-only control ===", flush=True)
        if not guest("dhcp", "--expect", "DHCP configured") or not fsck():
            return 1
        print("=== Repeated disk fault/recovery on the same volume ===", flush=True)
        for i in range(3):
            print(f"=== Recovery cycle {i + 1} ===", flush=True)
            guest_ok = guest("dhcp", "--then", "fault_inject_test",
                             "--expect", "FI_DISK_OK", "--expect", "FAULT_OK",
                             "--reject", "FAULT_FAIL")
            disk_ok = fsck()
            if not (guest_ok and disk_ok):
                return 1
        print("PASS: HBFS v4 recovery and allocation integrity", flush=True)
        return 0


if __name__ == "__main__":
    sys.exit(main())

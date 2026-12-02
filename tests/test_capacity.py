#!/usr/bin/env python3
"""Variable-capacity installation matrix (Phase 03/06 gate).

Installs onto sparse disks of representative sizes and asserts the outcome the
payload actually requires - never a hard-coded 2 GiB assumption. Each successful
size is installed, verified, booted with the media removed, and made to run a
native program. The insufficient size is refused before any write; the
over-ceiling size installs at the disclosed 2 GiB ceiling.

Usage:
    tests/test_capacity.py [--iso FILE] [--only SIZE_MIB] [--keep]

Env:
    CAPACITY_ALLOW_SKIP=1  exit 0 instead of failing when QEMU is missing.
"""

from __future__ import annotations

import os
import shutil
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import test_install as ti  # noqa: E402

# (label, MiB, expectation): "refuse" | "install" | "install-oversize"
# 18 MiB is the smallest disk the current payload fits on (17.4 MiB of
# archive blocks + filesystem front matter); 23 MiB is a deliberately
# irregular size.
MATRIX = [
    ("insufficient-17MiB", 17, "refuse"),
    ("smallest-18MiB", 18, "install"),
    ("irregular-23MiB", 23, "install"),
    ("64MiB", 64, "install"),
    ("128MiB", 128, "install"),
    ("256MiB", 256, "install"),
    ("512MiB", 512, "install"),
    ("768MiB", 768, "install"),
    ("1GiB", 1024, "install"),
    ("2GiB", 2048, "install"),
    ("over-ceiling-2050MiB", 2050, "install-oversize"),
]


def _install_and_boot(iso: Path, tmp: str, target: Path, expect_oversize: bool) -> None:
    """Install onto target, verify, then boot the installed disk alone."""
    proc, ser_path, mon_path = ti._boot(iso, tmp, target)
    try:
        ser = ti.SerialConsole(ser_path)
        mon = ti.Monitor(mon_path)
        ti._wait_boot(ser, proc, mon)
        ti._run_install(ser, mon, "2")
        if expect_oversize:
            if not ti._wait_serial(ser, "INSTALL_NOTE", 60):
                raise AssertionError("over-ceiling install did not disclose the surplus")
        if not ti._wait_serial(ser, "INSTALL_VERIFIED", 180):
            raise AssertionError("install did not verify: " + ser.text()[-4000:])
    finally:
        proc.terminate()
        proc.wait(timeout=10)

    if not ti._boot_magic(target):
        raise AssertionError("installed disk has no boot signature")

    proc, ser, mon = ti._boot_installed_alone(target, tmp, "cap")
    try:
        out = ti._drive(ser, mon, "banner LIVE", "Mellivora don't care", wait=10)
        if "Mellivora don't care" not in out:
            raise AssertionError("installed program did not run")
    finally:
        proc.terminate()
        proc.wait(timeout=10)


def run_one(iso: Path, tmp: str, label: str, size_mib: int, expectation: str) -> None:
    print(f"  capacity: {label} ...", end=" ", flush=True)
    target = ti._blank(tmp, f"{label}.img", size_mib)
    if expectation == "refuse":
        before = ti._sha256(target)
        proc, ser_path, mon_path = ti._boot(iso, tmp, target)
        try:
            ser = ti.SerialConsole(ser_path)
            mon = ti.Monitor(mon_path)
            ti._wait_boot(ser, proc, mon)
            ti._run_install(ser, mon, "2")
            if not ti._wait_serial(ser, "INSTALL_FAIL: disk too small", 60):
                raise AssertionError("insufficient disk was not refused: " + ser.text()[-2000:])
        finally:
            proc.terminate()
            proc.wait(timeout=10)
        if ti._sha256(target) != before:
            raise AssertionError("refused install modified the disk")
        if ti._boot_magic(target):
            raise AssertionError("refused install left a boot signature")
        print("PASS  (refused, disk untouched)")
        return

    _install_and_boot(iso, tmp, target, expectation == "install-oversize")
    print("PASS")


def main() -> int:
    args = sys.argv[1:]
    iso = Path(args[args.index("--iso") + 1] if "--iso" in args else ti.ISO)
    only = None
    if "--only" in args:
        only = int(args[args.index("--only") + 1])

    if not iso.is_file():
        print(f"FAIL  {iso} not found (run make live first)")
        return 1

    try:
        ti.find_qemu()
    except SystemExit:
        if os.environ.get("CAPACITY_ALLOW_SKIP") == "1":
            print("SKIP  capacity matrix: no QEMU found")
            return 0
        print("FAIL  capacity matrix: no QEMU found")
        return 1

    workdir = Path(tempfile.mkdtemp(prefix="mellivora-capacity-"))
    try:
        for label, size_mib, expectation in MATRIX:
            if only is not None and size_mib != only:
                continue
            run_one(iso, str(workdir), label, size_mib, expectation)
    finally:
        if "--keep" in args:
            print(f"  kept {workdir}")
        else:
            shutil.rmtree(workdir, ignore_errors=True)

    print()
    print("capacity: all checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""test_hbfs_disk_fault.py - one failing disk write at every step of a create.

programs/fi_disk_sweep.asm fails exactly one chosen write of a file create and
then judges its own result: the create must report the error, or succeed and
read back the bytes it was given. A success for a file that was rolled back -
what a commit marker that never reached the disk used to produce - reads back
empty, and the fixture says so.

The writes before the fault pass, so walking the position reaches the bitmap
sector, the free-count superblock, the directory entry and the commit marker,
which a failing budget can never reach: the journal marks the transaction
failed on the first write it cannot log.

Each position gets its own boot, because the failure leaves a recovery state
that the next mount is meant to replay - that replay is part of the test. After
the last position one more boot lets the journal settle, and offline strict
fsck has to agree: zero warnings, zero errors, no phantom allocation.

Usage: tests/test_hbfs_disk_fault.py [--positions N] [--keep]
Env:   FAULT_SWEEP_ALLOW_SKIP=1  exit 0 when QEMU or the image is missing.
"""

from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
POSITIONS = 26
CONTROL = 9999
FAIL = 0


def check(description: str, condition: bool, detail: str = "") -> None:
    global FAIL
    if condition:
        print(f"  PASS  {description}")
    else:
        FAIL += 1
        print(f"  FAIL  {description}{(': ' + detail) if detail else ''}")


def copy_disk(source: Path, dest: Path) -> None:
    if sys.platform == "darwin":
        if subprocess.run(["cp", "-c", str(source), str(dest)],
                          capture_output=True).returncode == 0:
            return
    shutil.copyfile(source, dest)


def qemu_drive(image: Path, *commands: str, wait: int = 25) -> dict:
    args = [sys.executable, str(ROOT / "tools" / "qemu_drive.py"),
            str(image), *commands, "--wait", str(wait), "--json"]
    proc = subprocess.run(args, capture_output=True, text=True, timeout=600)
    try:
        result = json.loads(proc.stdout[proc.stdout.index("{"):])
    except (ValueError, json.JSONDecodeError):
        return {"ok": False, "screen": "", "serial": "",
                "raw": proc.stdout[-400:], "stderr": proc.stderr[-400:]}
    result["ok"] = proc.returncode == 0 and result.get("ok") is True
    return result


def fsck_strict(image: Path) -> tuple[bool, str]:
    proc = subprocess.run([sys.executable, str(ROOT / "tools" / "fsck_hbfs.py"),
                           str(image), "--strict"],
                          capture_output=True, text=True)
    return proc.returncode == 0, (proc.stdout + proc.stderr).strip()


def main() -> int:
    global POSITIONS
    args = sys.argv[1:]
    keep = "--keep" in args
    if "--positions" in args:
        POSITIONS = int(args[args.index("--positions") + 1])

    image = ROOT / "mellivora.img"
    fixture = ROOT / "programs" / "fi_disk_sweep.bin"
    if not image.exists() or not fixture.exists():
        if os.environ.get("FAULT_SWEEP_ALLOW_SKIP") == "1":
            print("  SKIP  disk-write fault sweep: no image or fixture")
            return 0
        print("  FAIL  no image or fi_disk_sweep.bin (run 'make full' first)")
        return 1

    work = Path(tempfile.mkdtemp(prefix="fi-disk-sweep-"))
    try:
        copy = work / "sweep.img"
        copy_disk(image, copy)
        ok, report = fsck_strict(copy)
        check("the starting volume is consistent", ok, report[-300:])

        def probe(position: int) -> str:
            result = qemu_drive(copy, f"fi_disk_sweep {position}",
                                "--reject", "FI_SWEEP_FAIL")
            text = (result.get("screen") or "") + "\n" + (result.get("serial") or "")
            match = re.search(rf"FI_SWEEP_AT {position}=([EO])", text)
            if not result["ok"]:
                return "fail"
            return match.group(1) if match else "?"

        control = probe(CONTROL)
        check("an unfaulted create succeeds and reads back", control == "O",
              control)

        outcomes = []
        for position in range(POSITIONS):
            verdict = probe(position)
            outcomes.append(verdict)
        print("        positions: " + " ".join(
            f"{i}:{v}" for i, v in enumerate(outcomes)))

        bad = [i for i, v in enumerate(outcomes) if v not in ("E", "O")]
        check("every write position either reports the error or succeeds",
              not bad, f"positions with a bad verdict: {bad}")
        check("the sweep reaches writes that can fail",
              "E" in outcomes, "no position reported a failure")
        check("the sweep reaches the end of a create",
              "O" in outcomes, "no position completed the create")

        # One more boot lets the journal settle, then the volume has to be
        # exactly as consistent as it started.
        qemu_drive(copy, "sysinfo")
        ok, report = fsck_strict(copy)
        check("strict fsck after the whole sweep", ok, report[-400:])
        return 1 if FAIL else 0
    finally:
        if keep:
            print(f"  kept {work}")
        else:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())

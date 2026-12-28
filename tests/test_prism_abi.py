#!/usr/bin/env python3
"""test_prism_abi.py - prove the HB Prism ABI checker catches drift.

tools/check_prism_abi.py compares the client constants in kernel/prism.inc and
programs/lib/prism.inc and pins SYS_PRISM to row 210 of the dispatch table. A
checker that only prints PASS proves nothing, so this test mutates one value
at a time in a copy of those four files and requires the failure to name the
drifted constant. The real tree must come back clean.
"""

from __future__ import annotations

import contextlib
import importlib.util
import io
import shutil
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CHECKER_PATH = ROOT / "tools" / "check_prism_abi.py"

FILES = (
    "kernel/prism.inc",
    "programs/lib/prism.inc",
    "programs/syscalls.inc",
    "kernel/syscall.inc",
)

PASS = 0
FAIL = 0


def check(description, condition, detail=""):
    global PASS, FAIL
    if condition:
        PASS += 1
        print("  PASS  %s" % description)
    else:
        FAIL += 1
        print("  FAIL  %s%s" % (description, "  " + detail if detail else ""))


def load_checker():
    spec = importlib.util.spec_from_file_location("check_prism_abi", CHECKER_PATH)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def mirror(root: Path) -> Path:
    for name in FILES:
        target = root / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / name, target)
    return root


def run_checker(root: Path) -> tuple[int, str]:
    checker = load_checker()
    checker.ROOT = root
    checker.KERNEL = root / "kernel" / "prism.inc"
    checker.LIB = root / "programs" / "lib" / "prism.inc"
    checker.USER_SYSCALLS = root / "programs" / "syscalls.inc"
    checker.KERNEL_SYSCALLS = root / "kernel" / "syscall.inc"
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        rc = checker.main()
    return rc, out.getvalue()


def mutate(edits):
    root = mirror(Path(tempfile.mkdtemp(prefix="prism-abi-")))
    for path, old, new in edits:
        target = root / path
        text = target.read_text(encoding="utf-8")
        if old not in text:
            raise SystemExit(f"test_prism_abi: {path} has no {old!r} to change")
        target.write_text(text.replace(old, new, 1), encoding="utf-8")
    try:
        return run_checker(root)
    finally:
        shutil.rmtree(root, ignore_errors=True)


def main() -> int:
    rc, out = run_checker(ROOT)
    check("the real tree satisfies the ABI check", rc == 0, out.strip())

    rc, out = mutate([("programs/lib/prism.inc", "PRISM_OP_PUMP           equ 9",
                       "PRISM_OP_PUMP           equ 8")])
    check("a drifted operation number is refused",
          rc != 0 and "PRISM_OP_PUMP" in out, out.strip())

    rc, out = mutate([("programs/lib/prism.inc", "PRISM_MAX_WINDOW_W  equ 640",
                       "PRISM_MAX_WINDOW_W  equ 641")])
    check("a drifted client limit is refused",
          rc != 0 and "PRISM_MAX_WINDOW_W" in out, out.strip())

    rc, out = mutate([("programs/syscalls.inc", "SYS_PRISM         equ 210",
                       "SYS_PRISM         equ 211")])
    check("a renumbered SYS_PRISM is refused",
          rc != 0 and "SYS_PRISM" in out, out.strip())

    rc, out = mutate([("kernel/syscall.inc", "dd sys_prism            ; 210 SYS_PRISM",
                       "dd sys_gui              ; 210 SYS_PRISM")])
    check("a wrong dispatch handler is refused",
          rc != 0 and "sys_prism" in out, out.strip())

    print("  %d passed, %d failed" % (PASS, FAIL))
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())

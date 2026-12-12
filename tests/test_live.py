#!/usr/bin/env python3
"""Live optical boot gate test.

Boots mellivora-live.iso as the El Torito CD and asserts that the live
environment is a real filesystem in RAM, not a disguised disk image:

  1. boot from optical media with no hard disk - LIVE_BOOT, the RAM root is
     formatted and populated, every boot self-test passes, the shell is ready;
  2. the root is read-write - mkdir, write, read back, and a user-mode program
     from the archive (banner) runs;
  3. the root is volatile - a file written in one boot is gone after a warm
     reboot (the shell's own `reboot` command) boots the CD again;
  4. an attached sentinel disk is left byte-for-byte unchanged across a full
     boot, live session, and reboot - the RAM root never redirects a write to
     a real storage device.

Usage:
    tests/test_live.py [--iso FILE] [--keep]

Env:
    LIVE_ALLOW_SKIP=1    exit 0 instead of failing when QEMU is missing.
"""

from __future__ import annotations

import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ISO = ROOT / "mellivora-live.iso"
TOOLS = ROOT / "tools"

sys.path.insert(0, str(TOOLS))

from qemu_drive import Monitor, SerialConsole, _after_last, find_qemu, machine_args  # noqa: E402


def _sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _boot(iso: Path, disk: Path | None, tmp: str):
    """Start QEMU with the live CD; a sentinel disk, when given, sits on the
    secondary IDE master (the UTM topology), and the CD stays the boot device."""
    qemu = find_qemu()
    machine = machine_args()
    mon_path = os.path.join(tmp, "mon.sock")
    ser_path = os.path.join(tmp, "serial.sock")
    usb = "--usb" in sys.argv
    media = (["-drive", f"file={iso},format=raw,if=none,id=liveusb,cache=writethrough",
              "-device", "usb-storage,drive=liveusb,bootindex=1"] if usb else
             ["-drive", f"file={iso},media=cdrom,if=ide,index=0,cache=writethrough", "-boot", "d"])
    argv = [qemu] + machine + media + [
        "-display", "none",
        "-serial", f"unix:{ser_path},server=on,wait=on",
        "-monitor", f"unix:{mon_path},server,nowait",
    ]
    if disk is not None:
        argv += ["-drive", f"file={disk},format=raw,if=ide,index=2,cache=writethrough"]
    # No -no-reboot: the volatility case re-boots the CD with the shell's own
    # `reboot` command and waits for the marker on the same serial socket.
    proc = subprocess.Popen(argv, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return proc, mon_path, ser_path


def choose_live_menu(mon: Monitor, proc: subprocess.Popen, choice: str = "1") -> None:
    deadline = time.monotonic() + 45
    while time.monotonic() < deadline and proc.poll() is None:
        if "Choose (1-4)" in mon.screen():
            mon.send_key(choice)
            return
    raise AssertionError("Live boot menu not displayed")


def _wait_boot(ser: SerialConsole, proc: subprocess.Popen, mon: Monitor, timeout: float = 60.0) -> str:
    choose_live_menu(mon, proc)
    if not ser.wait_for("MELLIVORA_BOOT_OK", timeout, proc):
        raise AssertionError("boot marker never appeared; serial:\n" + ser.text())
    time.sleep(0.5)
    return ser.text()


def _send(ser: SerialConsole, cmd: str, wait: float = 1.5) -> None:
    ser.send_line(cmd)
    time.sleep(wait)


def _drive(ser: SerialConsole, mon: Monitor, cmd: str, expect: str, wait: float = 6.0) -> str:
    """Type a command and wait until `expect` appears in the output the command
    produced (the VGA screen after the command's echo, plus new serial text)."""
    ser_mark = len(ser.text())
    ser.send_line(cmd)
    deadline = time.time() + wait
    hay = ""
    while time.time() < deadline:
        hay = _after_last(mon.screen(), cmd) + "\n" + ser.text()[ser_mark:]
        if expect in hay:
            return hay
        time.sleep(0.1)
    return hay


def _reboot(ser: SerialConsole, proc: subprocess.Popen, mon: Monitor, timeout: float = 60.0) -> bool:
    """Issue the shell's `reboot` and wait for a *new* boot marker after it."""
    mark = len(ser.text())
    ser.send_line("reboot")
    choose_live_menu(mon, proc)
    deadline = time.time() + timeout
    while time.time() < deadline:
        if "MELLIVORA_BOOT_OK" in ser.text()[mark:]:
            return True
        if proc.poll() is not None:
            return False
        time.sleep(0.1)
    return False


def _required_markers(text: str) -> None:
    for marker in (
        "LIVE_BOOT",
        "LIVE_ROOT sectors=",
        "LIVE: root populated from archive",
        "hbfs: volume mounted",
        "LOCK_SELFTEST_OK",
        "PMM_SELFTEST_OK",
        "FPU_SELFTEST_OK",
        "AES_SELFTEST_OK",
        "LZ_SELFTEST_OK",
        "FONT_SELFTEST_OK",
        "ARGON2_SELFTEST_OK",
        "SHELL_READY",
    ):
        if marker not in text:
            raise AssertionError(f"missing marker {marker!r} in live boot output")
    if "CPU EXCEPTION" in text or "double fault" in text or "triple fault" in text:
        raise AssertionError("a CPU fault was reported during live boot")


def case_boot_and_fs(iso: Path, tmp: str) -> None:
    print("  live boot: removable media boot with no hard disk ...", end=" ", flush=True)
    proc, mon_path, ser_path = _boot(iso, None, tmp)
    try:
        ser = SerialConsole(ser_path)
        mon = Monitor(mon_path)
        boot_text = _wait_boot(ser, proc, mon)
        _required_markers(boot_text)

        # A real filesystem, not a picture of one: create, write, read back.
        _send(ser, "mkdir /livetest")
        _send(ser, "echo live-sentinel-42 > /livetest/s.txt")
        out = _drive(ser, mon, "cat /livetest/s.txt", "live-sentinel-42")
        if "live-sentinel-42" not in out:
            raise AssertionError("written file did not read back: " + out[-200:])

        # A user-mode program that came from the archive, not from a disk.
        out = _drive(ser, mon, "banner LIVE", "Mellivora don't care", wait=8.0)
        if "Mellivora don't care" not in out:
            raise AssertionError("banner program did not run from the RAM root")
        print("PASS")
    finally:
        proc.terminate()


def case_volatile(iso: Path, tmp: str) -> None:
    print("  live boot: RAM root is volatile across reboot ...", end=" ", flush=True)
    proc, mon_path, ser_path = _boot(iso, None, tmp)
    try:
        ser = SerialConsole(ser_path)
        mon = Monitor(mon_path)
        _wait_boot(ser, proc, mon)
        _send(ser, "echo gone-after-reboot > /volatile.txt")
        out = _drive(ser, mon, "cat /volatile.txt", "gone-after-reboot")
        if "gone-after-reboot" not in out:
            raise AssertionError("RAM root file was never created")

        # The shell's own reboot command: this is the same restart the
        # installer's completion screen must perform, exercised here first.
        if not _reboot(ser, proc, mon):
            raise AssertionError("reboot did not return to the boot marker")
        time.sleep(0.5)
        out = _drive(ser, mon, "cat /volatile.txt", "File not found", wait=6.0)
        if "File not found" not in out or "gone-after-reboot" in out:
            raise AssertionError("RAM root file survived a reboot")
        print("PASS")
    finally:
        proc.terminate()


def case_sentinel_untouched(iso: Path, tmp: str) -> None:
    print("  live boot: sentinel disk left untouched ...", end=" ", flush=True)
    sentinel = Path(tmp) / "sentinel.img"
    size = 16 * 1024 * 1024
    marker = b"MELLIVORA-SENTINEL-"
    pattern = (marker * ((size + len(marker) - 1) // len(marker)))[:size]
    assert len(pattern) == size
    sentinel.write_bytes(pattern)
    before = _sha256(sentinel)

    proc, mon_path, ser_path = _boot(iso, sentinel, tmp)
    try:
        ser = SerialConsole(ser_path)
        mon = Monitor(mon_path)
        boot_text = _wait_boot(ser, proc, mon)
        # The CD is primary master (P) and the disk secondary master (A):
        # the live session must see both without ever writing to the disk.
        expected = "ATA_SLOTS --A-" if "--usb" in sys.argv else "ATA_SLOTS P-A-"
        if expected not in boot_text:
            raise AssertionError(
                "expected CD primary, disk secondary topology; got:\n" + boot_text)
        _send(ser, "echo live-write-only > /sentinel-test.txt")
        _send(ser, "mkdir /more-ram")

        # Reboot and boot the CD again: a full second live session.
        if not _reboot(ser, proc, mon):
            raise AssertionError("reboot with sentinel disk did not return to boot")
    finally:
        proc.terminate()
        proc.wait(timeout=10)

    after = _sha256(sentinel)
    if before != after:
        raise AssertionError(
            f"sentinel disk was modified during a live session "
            f"({before} -> {after})")
    print("PASS")


def main() -> int:
    args = sys.argv[1:]
    iso = Path(args[args.index("--iso") + 1] if "--iso" in args else ISO)

    if not iso.is_file():
        print(f"FAIL  {iso} not found (run install/tools/build_live_iso.sh first)")
        return 1

    try:
        find_qemu()
    except SystemExit:
        if os.environ.get("LIVE_ALLOW_SKIP") == "1":
            print("SKIP  live boot test: no QEMU found on this host")
            return 0
        print("FAIL  live boot test: no QEMU found")
        return 1

    media_before = _sha256(iso)
    workdir = Path(tempfile.mkdtemp(prefix="mellivora-live-"))
    try:
        case_boot_and_fs(iso, str(workdir))
        case_volatile(iso, str(workdir))
        case_sentinel_untouched(iso, str(workdir))
    finally:
        if "--keep" in args:
            print(f"  kept {workdir}")
        else:
            shutil.rmtree(workdir, ignore_errors=True)

    print()
    if _sha256(iso) != media_before:
        raise AssertionError("Live boot media modified")
    print("live boot: all checks passed; boot media unchanged")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

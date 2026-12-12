#!/usr/bin/env python3
"""Native installer gate test (Phase 03).

Drives `install` from the live shell over COM1 and asserts the native
file-by-file installation, not an image copy:

  1. a full install onto a blank disk, the installed disk boots alone, and a
     user-mode program runs from it;
  2. cancellation at target selection leaves the disk untouched;
  3. cancellation at the typed model confirmation leaves the disk untouched;
  4. an undersized disk is refused before anything is written;
  5. a simulated write failure (the FI_IO fault hook) is reported and the disk
     is never marked bootable;
  6. a second, unselected sentinel disk is left byte-for-byte unchanged.

Usage:
    tests/test_install.py [--iso FILE] [--keep]

Env:
    INSTALL_ALLOW_SKIP=1  exit 0 instead of failing when QEMU is missing.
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


def _boot_magic(path: Path) -> bool:
    """True when the disk's sector 0 ends with the boot signature."""
    with path.open("rb") as f:
        f.seek(510)
        return f.read(2) == b"\x55\xaa"


def _boot(iso: Path, tmp: str, target: Path | None, sentinel: Path | None = None):
    """Boot the live CD. target sits on secondary master (slot 2), sentinel on
    primary slave (slot 1), the CD on primary master (slot 0)."""
    qemu = find_qemu()
    machine = machine_args()
    mon_path = os.path.join(tmp, "mon.sock")
    ser_path = os.path.join(tmp, "serial.sock")
    argv = [qemu] + machine + [
        "-drive", f"file={iso},media=cdrom,if=ide,index=0,cache=writethrough",
        "-boot", "d", "-display", "none",
        "-serial", f"unix:{ser_path},server=on,wait=on",
        "-monitor", f"unix:{mon_path},server,nowait",
    ]
    if sentinel is not None:
        argv += ["-drive", f"file={sentinel},format=raw,if=ide,index=1,cache=writethrough"]
    if target is not None:
        argv += ["-drive", f"file={target},format=raw,if=ide,index=2,cache=writethrough"]
    proc = subprocess.Popen(argv, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return proc, ser_path, mon_path


from test_live import choose_live_menu

def _wait_boot(ser: SerialConsole, proc: subprocess.Popen, mon: Monitor) -> str:
    choose_live_menu(mon, proc)
    if not ser.wait_for("MELLIVORA_BOOT_OK", 60, proc):
        raise AssertionError("live CD never reached the shell")
    time.sleep(0.5)
    return ser.text()


def _drive(ser: SerialConsole, mon: Monitor, cmd: str, expect: str, wait: float = 8.0) -> str:
    mark = len(ser.text())
    ser.send_line(cmd)
    deadline = time.time() + wait
    hay = ""
    while time.time() < deadline:
        hay = _after_last(mon.screen(), cmd) + "\n" + ser.text()[mark:]
        if expect in hay:
            return hay
        time.sleep(0.1)
    return hay


def _send(ser: SerialConsole, cmd: str, wait: float = 1.5) -> None:
    ser.send_line(cmd)
    time.sleep(wait)


def _wait_serial(ser: SerialConsole, marker: str, timeout: float = 60.0) -> bool:
    deadline = time.time() + timeout
    while time.time() < deadline:
        if marker in ser.text():
            return True
        time.sleep(0.1)
    return False


def _blank(tmp: str, name: str, mb: int) -> Path:
    p = Path(tmp) / name
    with p.open("wb") as f:
        f.truncate(mb * 1024 * 1024)
    return p


def _run_install(ser: SerialConsole, mon: Monitor, slot: str) -> None:
    _send(ser, "install")
    if not _wait_serial(ser, "INSTALL_TARGETS", 20):
        raise AssertionError("installer did not enumerate targets")
    time.sleep(0.5)
    import re
    slots = list(dict.fromkeys(re.findall(r"INSTALL_DEV (\d+):", ser.text())))
    if slot not in slots:
        raise AssertionError(f"target {slot} absent from {slots}")
    for _ in range(slots.index(slot)):
        mon.send_key("down")
    mon.send_key("ret")
    if not _wait_serial(ser, "INSTALL_CONFIRM", 20):
        raise AssertionError("installer did not ask for confirmation")
    time.sleep(0.3)
    mon.send_key("right")
    mon.send_key("ret")


def case_full_install(iso: Path, tmp: str, size_mb: int = 128) -> None:
    print(f"  install: {size_mb} MiB full install boots the installed disk ...", end=" ", flush=True)
    target = _blank(tmp, "target.img", size_mb)
    proc, ser_path, mon_path = _boot(iso, tmp, target)
    try:
        ser = SerialConsole(ser_path)
        mon = Monitor(mon_path)
        _wait_boot(ser, proc, mon)
        _run_install(ser, mon, "2")
        if not _wait_serial(ser, "INSTALL_VERIFIED", 120):
            raise AssertionError("install did not verify: " + ser.text()[-4000:] + "\n" + mon.screen())
        if not _wait_serial(ser, "Installation complete", 20):
            raise AssertionError("install did not reach completion")
    finally:
        proc.terminate()
        proc.wait(timeout=10)

    if not _boot_magic(target):
        raise AssertionError("installed disk has no boot signature")

    # Boot the installed disk alone (no CD).
    qemu = find_qemu()
    machine = machine_args()
    mon_path = os.path.join(tmp, "boot-mon.sock")
    ser_path = os.path.join(tmp, "boot-ser.sock")
    proc = subprocess.Popen(
        [qemu] + machine +
        ["-drive", f"file={target},format=raw,if=ide,index=0,cache=writethrough",
         "-boot", "c", "-display", "none", "-no-reboot",
         "-serial", f"unix:{ser_path},server=on,wait=on",
         "-monitor", f"unix:{mon_path},server,nowait"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        ser = SerialConsole(ser_path)
        if not ser.wait_for("MELLIVORA_BOOT_OK", 60, proc):
            raise AssertionError("installed disk did not boot")
        time.sleep(0.5)
        mon = Monitor(mon_path)
        out = _drive(ser, mon, "banner LIVE", "Mellivora don't care", wait=10)
        if "Mellivora don't care" not in out:
            raise AssertionError("installed program did not run")
    finally:
        proc.terminate()
        proc.wait(timeout=10)
    print("PASS")


def case_boot_menu_install(iso: Path, tmp: str) -> None:
    print("  install: boot menu 'Install' auto-runs the installer ...", end=" ", flush=True)
    target = _blank(tmp, "target.img", 128)
    proc, ser_path, mon_path = _boot(iso, tmp, target)
    try:
        ser = SerialConsole(ser_path)
        mon = Monitor(mon_path)
        choose_live_menu(mon, proc, "2")
        if not _wait_serial(ser, "MELLIVORA_BOOT_OK", 90):
            raise AssertionError("live CD did not boot from the menu choice")
        if not _wait_serial(ser, "INSTALL_START", 30):
            raise AssertionError("menu Install choice did not start the installer")
        if not _wait_serial(ser, "INSTALL_TARGETS", 20):
            raise AssertionError("installer did not enumerate targets")
    finally:
        proc.terminate()
        proc.wait(timeout=10)
    print("PASS")


def case_keyboard_install(iso: Path, tmp: str) -> None:
    """Exercise the graphical keyboard and primary-master disk topology."""
    print("  install: PS/2 keyboard, slot 0, confirmation and verification ...", end=" ", flush=True)
    target = _blank(tmp, "keyboard-target.img", 512)
    mon_path = os.path.join(tmp, "keyboard-mon.sock")
    ser_path = os.path.join(tmp, "keyboard-ser.sock")
    proc = subprocess.Popen(
        [find_qemu()] + machine_args() + [
            "-drive", f"file={target},format=raw,if=ide,index=0",
            "-drive", f"file={iso},media=cdrom,if=ide,index=2",
            "-boot", "d", "-display", "none",
            "-serial", f"unix:{ser_path},server=on,wait=on",
            "-monitor", f"unix:{mon_path},server,nowait"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        ser = SerialConsole(ser_path)
        mon = Monitor(mon_path)
        choose_live_menu(mon, proc, "2")
        if not _wait_serial(ser, "INSTALL_TARGETS", 90):
            raise AssertionError("installer did not enumerate targets")
        time.sleep(1)
        mon.send_key("ret")
        if not _wait_serial(ser, "INSTALL_CONFIRM", 20):
            raise AssertionError("keyboard selection did not reach confirmation: " + mon.screen())
        mon.send_key("right")
        mon.send_key("ret")
        if not _wait_serial(ser, "INSTALL_VERIFIED", 120):
            raise AssertionError("keyboard installation did not verify: " + mon.screen())
    finally:
        proc.terminate()
        proc.wait(timeout=10)
    if not _boot_magic(target):
        raise AssertionError("keyboard installation lacks boot signature")
    print("PASS")


def _boot_installed_alone(target: Path, tmp: str, tag: str):
    """Boot the installed disk with no CD, and wait for the shell."""
    qemu = find_qemu()
    machine = machine_args()
    mon_path = os.path.join(tmp, f"{tag}-mon.sock")
    ser_path = os.path.join(tmp, f"{tag}-ser.sock")
    proc = subprocess.Popen(
        [qemu] + machine +
        ["-drive", f"file={target},format=raw,if=ide,index=0,cache=writethrough",
         "-boot", "c", "-display", "none",
         "-serial", f"unix:{ser_path},server=on,wait=on",
         "-monitor", f"unix:{mon_path},server,nowait"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ser = SerialConsole(ser_path)
    if not ser.wait_for("MELLIVORA_BOOT_OK", 60, proc):
        proc.terminate()
        raise AssertionError("installed disk did not boot")
    time.sleep(0.5)
    mon = Monitor(mon_path)
    return proc, ser, mon


def case_persistence(iso: Path, tmp: str) -> None:
    print("  install: installed disk persists files across reboot ...", end=" ", flush=True)
    target = _blank(tmp, "target.img", 128)
    proc, ser_path, mon_path = _boot(iso, tmp, target)
    try:
        ser = SerialConsole(ser_path)
        mon = Monitor(mon_path)
        _wait_boot(ser, proc, mon)
        _run_install(ser, mon, "2")
        if not _wait_serial(ser, "INSTALL_VERIFIED", 120):
            raise AssertionError("install did not verify")
    finally:
        proc.terminate()
        proc.wait(timeout=10)

    proc, ser, mon = _boot_installed_alone(target, tmp, "persist")
    try:
        _send(ser, "echo persists-after-reboot > /persist.txt")
        out = _drive(ser, mon, "cat /persist.txt", "persists-after-reboot")
        if "persists-after-reboot" not in out:
            raise AssertionError("file did not persist on the installed disk")
        # Reboot the installed disk and prove the file survives.
        mark = len(ser.text())
        ser.send_line("reboot")
        deadline = time.time() + 60
        while time.time() < deadline and "MELLIVORA_BOOT_OK" not in ser.text()[mark:]:
            time.sleep(0.1)
        if "MELLIVORA_BOOT_OK" not in ser.text()[mark:]:
            raise AssertionError("installed disk did not reboot")
        time.sleep(0.5)
        out = _drive(ser, mon, "cat /persist.txt", "persists-after-reboot")
        if "persists-after-reboot" not in out:
            raise AssertionError("file did not survive the installed disk's reboot")
    finally:
        proc.terminate()
        proc.wait(timeout=10)
    print("PASS")


def case_empty_cd_boot(iso: Path, tmp: str) -> None:
    print("  install: installed disk boots with an empty CD drive ...", end=" ", flush=True)
    target = _blank(tmp, "target.img", 128)
    proc, ser_path, mon_path = _boot(iso, tmp, target)
    try:
        ser = SerialConsole(ser_path)
        mon = Monitor(mon_path)
        _wait_boot(ser, proc, mon)
        _run_install(ser, mon, "2")
        if not _wait_serial(ser, "INSTALL_VERIFIED", 120):
            raise AssertionError("install did not verify")
    finally:
        proc.terminate()
        proc.wait(timeout=10)

    # The UTM topology: an (empty) CD-ROM stays on primary master and the
    # installed disk is on secondary master. Booting the hard disk must not
    # require removing or reordering the optical drive.
    qemu = find_qemu()
    machine = machine_args()
    mon_path = os.path.join(tmp, "cd-mon.sock")
    ser_path = os.path.join(tmp, "cd-ser.sock")
    proc = subprocess.Popen(
        [qemu] + machine +
        ["-drive", "if=ide,index=0,media=cdrom",          # empty CD drive
         "-drive", f"file={target},format=raw,if=ide,index=2,cache=writethrough",
         "-boot", "c", "-display", "none", "-no-reboot",
         "-serial", f"unix:{ser_path},server=on,wait=on",
         "-monitor", f"unix:{mon_path},server,nowait"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        ser = SerialConsole(ser_path)
        if not ser.wait_for("MELLIVORA_BOOT_OK", 60, proc):
            raise AssertionError("installed disk did not boot with the empty CD drive")
        time.sleep(0.5)
        mon = Monitor(mon_path)
        out = _drive(ser, mon, "banner LIVE", "Mellivora don't care", wait=10)
        if "Mellivora don't care" not in out:
            raise AssertionError("installed program did not run")
    finally:
        proc.terminate()
        proc.wait(timeout=10)
    print("PASS")


def case_cancel_selection(iso: Path, tmp: str) -> None:
    print("  install: cancel at selection ...", end=" ", flush=True)
    target = _blank(tmp, "target.img", 128)
    before = _sha256(target)
    proc, ser_path, mon_path = _boot(iso, tmp, target)
    try:
        ser = SerialConsole(ser_path)
        mon = Monitor(mon_path)
        _wait_boot(ser, proc, mon)
        _send(ser, "install")
        if not _wait_serial(ser, "INSTALL_TARGETS", 20):
            raise AssertionError("installer did not enumerate targets")
        mon.send_key("esc")
        if not _wait_serial(ser, "INSTALL: cancelled", 10):
            raise AssertionError("installer did not cancel")
    finally:
        proc.terminate()
        proc.wait(timeout=10)
    if _sha256(target) != before:
        raise AssertionError("cancelled install modified the disk")
    print("PASS")


def case_cancel_confirmation(iso: Path, tmp: str) -> None:
    print("  install: cancel at confirmation ...", end=" ", flush=True)
    target = _blank(tmp, "target.img", 128)
    before = _sha256(target)
    proc, ser_path, mon_path = _boot(iso, tmp, target)
    try:
        ser = SerialConsole(ser_path)
        mon = Monitor(mon_path)
        _wait_boot(ser, proc, mon)
        _send(ser, "install")
        if not _wait_serial(ser, "INSTALL_TARGETS", 20):
            raise AssertionError("installer did not enumerate targets")
        mon.send_key("ret")
        if not _wait_serial(ser, "INSTALL_CONFIRM", 20):
            raise AssertionError("installer did not ask for confirmation")
        mon.send_key("ret")  # default Go Back, never erase
        time.sleep(0.5)
        mon.send_key("esc")
        if not _wait_serial(ser, "cancelled", 10):
            raise AssertionError("installer did not cancel after safe default Go Back")
    finally:
        proc.terminate()
        proc.wait(timeout=10)
    if _sha256(target) != before:
        raise AssertionError("cancelled install modified the disk")
    print("PASS")


def case_undersize(iso: Path, tmp: str) -> None:
    print("  install: undersized disk refused ...", end=" ", flush=True)
    target = _blank(tmp, "tiny.img", 4)
    before = _sha256(target)
    proc, ser_path, mon_path = _boot(iso, tmp, target)
    try:
        ser = SerialConsole(ser_path)
        mon = Monitor(mon_path)
        _wait_boot(ser, proc, mon)
        _run_install(ser, mon, "2")
        if not _wait_serial(ser, "INSTALL_FAIL: disk too small", 20):
            raise AssertionError("undersized disk was not refused")
    finally:
        proc.terminate()
        proc.wait(timeout=10)
    if _sha256(target) != before:
        raise AssertionError("refused install modified the disk")
    print("PASS")


def case_write_failure(iso: Path, tmp: str) -> None:
    print("  install: simulated write failure ...", end=" ", flush=True)
    target = _blank(tmp, "target.img", 128)
    proc, ser_path, mon_path = _boot(iso, tmp, target)
    try:
        ser = SerialConsole(ser_path)
        mon = Monitor(mon_path)
        _wait_boot(ser, proc, mon)
        _send(ser, "fi_io")                 # arm every disk write to fail
        _run_install(ser, mon, "2")
        if not _wait_serial(ser, "INSTALL_FAIL", 30):
            raise AssertionError("write failure was not reported")
    finally:
        proc.terminate()
        proc.wait(timeout=10)
    if _boot_magic(target):
        raise AssertionError("failed install left a boot signature")
    print("PASS")


def case_reinstall_failure(iso: Path, tmp: str) -> None:
    print("  install: failure after invalidating a previously bootable disk ...",
          end=" ", flush=True)
    target = _blank(tmp, "reinstall-target.img", 128)
    with target.open("r+b") as f:
        f.seek(510)
        f.write(b"\x55\xaa")
    if not _boot_magic(target):
        raise AssertionError("fixture is missing its old boot signature")
    proc, ser_path, mon_path = _boot(iso, tmp, target)
    try:
        ser = SerialConsole(ser_path)
        mon = Monitor(mon_path)
        _wait_boot(ser, proc, mon)
        _send(ser, "fi_io 1")  # allow invalidation; fail following format writes
        _run_install(ser, mon, "2")
        if not _wait_serial(ser, "INSTALL_FAIL: filesystem format", 30):
            raise AssertionError("expected post-invalidation format failure: " +
                                 ser.text()[-2000:])
        if "INSTALL_VERIFIED" in ser.text():
            raise AssertionError("failed reinstall reported verification")
    finally:
        proc.terminate()
        proc.wait(timeout=10)
    if _boot_magic(target):
        raise AssertionError("failed reinstall retained old boot signature")
    print("PASS")


def case_sentinel_untouched(iso: Path, tmp: str) -> None:
    print("  install: second disk left untouched ...", end=" ", flush=True)
    target = _blank(tmp, "target.img", 128)
    sentinel = _blank(tmp, "sentinel.img", 64)
    with sentinel.open("r+b") as f:
        f.write(b"MELLIVORA-SENTINEL-DISK" * 4096)
    before = _sha256(sentinel)

    proc, ser_path, mon_path = _boot(iso, tmp, target, sentinel)
    try:
        ser = SerialConsole(ser_path)
        mon = Monitor(mon_path)
        _wait_boot(ser, proc, mon)
        _run_install(ser, mon, "2")
        if not _wait_serial(ser, "INSTALL_VERIFIED", 120):
            raise AssertionError("install did not verify")
    finally:
        proc.terminate()
        proc.wait(timeout=10)

    if _sha256(sentinel) != before:
        raise AssertionError("sentinel disk was modified during install")
    print("PASS")


def case_chainload_menu(iso: Path, tmp: str) -> None:
    """Exercise option 4 and recover from an unbootable disk on the actual menu."""
    print("  install: optical menu chainload and failed-chainload recovery ...", end=" ", flush=True)
    target = _blank(tmp, "chainload-target.img", 128)
    # First prove failed chainload returns to a working optical menu.
    proc, ser_path, mon_path = _boot(iso, tmp, target)
    try:
        ser = SerialConsole(ser_path)
        mon = Monitor(mon_path)
        choose_live_menu(mon, proc, "4")
        choose_live_menu(mon, proc, "2")
        if not _wait_serial(ser, "INSTALL_TARGETS", 90):
            raise AssertionError("optical installation did not start after failed chainload: " + mon.screen())
        time.sleep(1)
        mon.send_key("ret")
        if not _wait_serial(ser, "INSTALL_CONFIRM", 20):
            raise AssertionError("confirmation missing")
        mon.send_key("right")
        mon.send_key("ret")
        if not _wait_serial(ser, "Installation complete", 120):
            raise AssertionError("install failed")
    finally:
        proc.terminate()
        proc.wait(timeout=10)

    for choice in ("4", "1", "2"):
        proc, ser_path, mon_path = _boot(iso, tmp, target)
        try:
            ser = SerialConsole(ser_path)
            mon = Monitor(mon_path)
            choose_live_menu(mon, proc, choice)
            if not _wait_serial(ser, "MELLIVORA_BOOT_OK", 90):
                raise AssertionError("menu choice " + choice + " failed: " + mon.screen())
            if choice == "4" and "LIVE_BOOT" in ser.text():
                raise AssertionError("chainload unexpectedly booted the live root")
            if choice == "1" and "LIVE_BOOT" not in ser.text():
                raise AssertionError("Try did not boot the live root")
            if choice == "2" and not _wait_serial(ser, "INSTALL_TARGETS", 30):
                raise AssertionError("Install did not start with installed disk attached")
        finally:
            proc.terminate()
            proc.wait(timeout=10)
    print("PASS")


def main() -> int:
    args = sys.argv[1:]
    iso = Path(args[args.index("--iso") + 1] if "--iso" in args else ISO)

    if not iso.is_file():
        print(f"FAIL  {iso} not found (run make live first)")
        return 1

    try:
        find_qemu()
    except SystemExit:
        if os.environ.get("INSTALL_ALLOW_SKIP") == "1":
            print("SKIP  install test: no QEMU found")
            return 0
        print("FAIL  install test: no QEMU found")
        return 1

    workdir = Path(tempfile.mkdtemp(prefix="mellivora-install-"))
    try:
        if "--size-mib" in args:
            case_full_install(iso, str(workdir), int(args[args.index("--size-mib") + 1]))
            return 0
        case_full_install(iso, str(workdir))
        case_boot_menu_install(iso, str(workdir))
        case_keyboard_install(iso, str(workdir))
        case_chainload_menu(iso, str(workdir))
        case_persistence(iso, str(workdir))
        case_empty_cd_boot(iso, str(workdir))
        case_cancel_selection(iso, str(workdir))
        case_cancel_confirmation(iso, str(workdir))
        case_undersize(iso, str(workdir))
        case_write_failure(iso, str(workdir))
        case_reinstall_failure(iso, str(workdir))
        case_sentinel_untouched(iso, str(workdir))
    finally:
        if "--keep" in args:
            print(f"  kept {workdir}")
        else:
            shutil.rmtree(workdir, ignore_errors=True)

    print()
    print("install: all checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

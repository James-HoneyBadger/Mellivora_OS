#!/usr/bin/env python3
"""EHCI USB keyboard gate for the i8042-less machine.

Reproduces the condition that originally wedged the installer wizard in UTM:
the PS/2 controller is disabled and the only keyboard is a USB keyboard on an
EHCI (USB 2.0) controller. Boots the live ISO with no hard disk, types a
command through the USB keyboard, and asserts the shell ran it.

Usage:
    tests/test_ehci_keyboard.py [--iso FILE] [--keep]

Env:
    LIVE_ALLOW_SKIP=1    exit 0 instead of failing when QEMU is missing.
"""

from __future__ import annotations

import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ISO = ROOT / "mellivora-live.iso"
TOOLS = ROOT / "tools"

sys.path.insert(0, str(TOOLS))

from qemu_drive import Monitor, SerialConsole, find_qemu, machine_args  # noqa: E402


def _utm_machine() -> list[str]:
    """The UTM topology: ordinary PC IDE, i8042 disabled, USB 2.0 (EHCI)."""
    args = [a for a in machine_args() if a != "-usb"]
    out: list[str] = []
    i = 0
    while i < len(args):
        if args[i] == "-machine":
            out += ["-machine", "pc,i8042=off"]
            i += 2
        else:
            out.append(args[i])
            i += 1
    return out


def main() -> int:
    iso = Path(sys.argv[sys.argv.index("--iso") + 1] if "--iso" in sys.argv else ISO)
    qemu = find_qemu()
    tmp = tempfile.mkdtemp(prefix="mellivora-ehci-kbd-")
    mon_path = os.path.join(tmp, "mon.sock")
    ser_path = os.path.join(tmp, "serial.sock")

    argv = [qemu] + _utm_machine() + [
        "-drive", f"file={iso},media=cdrom,if=ide,index=0,cache=writethrough",
        "-boot", "d", "-display", "none", "-no-reboot",
        "-serial", f"unix:{ser_path},server=on,wait=on",
        "-monitor", f"unix:{mon_path},server,nowait",
        "-device", "usb-ehci",
        "-device", "usb-kbd",
    ]
    if "--mixed" in sys.argv:
        argv = argv[:-4] + ["-usb", "-device", "usb-tablet,bus=usb-bus.0", "-device", "usb-mouse,bus=usb-bus.0", "-device", "usb-kbd,bus=usb-bus.0"]
    proc = subprocess.Popen(argv, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        ser = SerialConsole(ser_path)
        mon = Monitor(mon_path)

        # Select "Try" at the boot menu through the USB keyboard (the menu
        # waits indefinitely; SeaBIOS serves INT 16h from the USB keyboard).
        deadline = time.time() + 45
        while time.time() < deadline and proc.poll() is None:
            if "Choose (1-4)" in mon.screen():
                mon.send_key("1")
                break
            time.sleep(0.2)

        if not ser.wait_for("MELLIVORA_BOOT_OK", 75, proc):
            print("EHCI keyboard gate: boot never reached the shell")
            print(ser.text()[-2000:])
            return 1

        # The keyboard is enumerated by the kernel, not by SeaBIOS.
        if "hid endpoint" not in ser.text():
            print("EHCI keyboard gate: the USB keyboard never enumerated")
            return 1

        # Use a unique output marker, not merely command echo or a prompt.
        deadline = time.time() + 20
        while time.time() < deadline and "Lair:" not in mon.screen():
            time.sleep(0.3)
        for ch in "echo kbdgate":
            mon.send_key("spc" if ch == " " else ch, 0.12)
        mon.send_key("left")
        mon.send_key("left")
        if "echo kbdgate" not in mon.screen():
            print("EHCI keyboard gate: cursor movement erased text")
            return 1
        mon.send_key("ret")
        deadline = time.time() + 15
        while time.time() < deadline:
            screen = mon.screen()
            if any(line.strip() == "kbdgate" for line in screen.splitlines()):
                break
        else:
            print("EHCI keyboard gate: full edited command did not execute")
            print(screen)
            return 1

        print("EHCI keyboard gate: i8042-less USB keyboard reached the shell and ran a command")
        return 0
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()


if __name__ == "__main__":
    if os.environ.get("LIVE_ALLOW_SKIP") == "1" and not find_qemu():
        sys.exit(0)
    raise SystemExit(main())

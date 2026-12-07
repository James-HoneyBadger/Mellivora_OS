#!/usr/bin/env python3
"""Check BHive enumerates the real HBFS root and renders a readable window.

The count BHive reports must match an independent enumeration of the directory
the guest actually sees after boot. The shell's ``dir`` short format walks the
raw HBFS directory blocks (not SYS_READDIR), so its total is an independent
reference for BHive's own readdir loop. The test also exercises selection,
F5 refresh, mouse click and close on a disposable copy of the image, and
verifies the source image is byte-identical afterwards.
"""
import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from test_desktop import Desktop, copy_image, machine_args, qd, sha256_file

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
import populate

ALLOW_SKIP = os.environ.get("BHIVE_ALLOW_SKIP", "0") == "1"


def source_root_count(path: Path) -> int:
    """Non-free, non-stream entries in the source image's root directory."""
    with path.open("rb") as f:
        f.seek(populate.HBFS_ROOT_DIR_START * 512)
        directory = f.read(populate.HBFS_ROOT_DIR_SIZE)
    return sum(directory[i + 253] not in (0, 6)
               for i in range(0, len(directory) - 287, 288))


def dir_total(desk) -> int:
    """The ``NN file(s)`` total the shell prints, read from the text buffer."""
    screen = desk.monitor.screen()
    match = re.search(r"(\d+)\s+file\(s\)", screen)
    assert match, "shell dir output had no file count:\n" + screen[-800:]
    return int(match.group(1))


def main():
    source = Path(sys.argv[1] if len(sys.argv) > 1 else ROOT / "mellivora.img").resolve()
    try:
        qemu = qd.find_qemu()
    except SystemExit:
        qemu = None
    if not qemu:
        if ALLOW_SKIP:
            print("  SKIP  bhive tests: no QEMU found on this host")
            return 0
        raise SystemExit("FAIL bhive tests: no QEMU found")
    source_count = source_root_count(source)
    assert source_count > 1, "test needs a populated root"
    src_hash = sha256_file(str(source))

    with tempfile.TemporaryDirectory(prefix="bhive-test-") as tmp:
        image = Path(tmp) / "disk.img"
        copy_image(str(source), str(image))
        mon = str(Path(tmp) / "mon.sock")
        ser = str(Path(tmp) / "ser.sock")
        proc = subprocess.Popen([qemu] + machine_args() + [
            "-drive", f"file={image},format=raw,if=ide,cache=writethrough",
            "-boot", "c", "-display", "none", "-no-reboot",
            "-serial", f"unix:{ser},server=on,wait=on",
            "-monitor", f"unix:{mon},server,nowait"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            serial = qd.SerialConsole(ser)
            assert serial.wait_for("MELLIVORA_BOOT_OK", 90, proc)
            assert serial.wait_for("SHELL_READY", 30, proc), "shell never became ready"
            desk = Desktop(proc, qd.Monitor(mon), serial, tmp)

            # Independent reference: the shell's own listing of the directory
            # the guest has after boot, including whatever the system created.
            serial.send_line("dir")
            expected = None
            for _ in range(40):
                if proc.poll() is not None:
                    break
                try:
                    expected = dir_total(desk)
                    break
                except AssertionError:
                    time.sleep(0.25)
            assert expected is not None, "shell dir produced no file count"

            serial.send_line("burrows")
            assert desk.wait_for("[burrows] desktop up", 30)
            desk.key("f1")
            desk.type_text("bhive")
            desk.key("ret")
            assert desk.wait_for("[bhive] entries ", 45), serial.text()[-1000:]
            marker = f"[bhive] entries {expected:03d}"
            assert desk.wait_for(marker, 10), serial.text()[-1000:]
            assert desk.screendump("bhive") == (1024, 768)

            # Selection, refresh and mouse all work without a fault. The mouse
            # starts at screen centre (512,384); move it inside the BHive
            # window (80,50..720,410) and click a file row.
            desk.key("down")
            desk.key("up")
            desk.monitor.send_mouse(-312, -264)
            desk.monitor.send_button(1)
            desk.monitor.send_button(0)
            desk.key("f5")
            assert desk.wait_for_count(marker, 2, 30), serial.text()[-1000:]
            desk.key("esc")
            assert not re.search(r"CPU EXCEPTION|PAGE FAULT|fault @", serial.text())
            print(f"PASS BHive lists {expected} root entries "
                  f"(source {source_count}), refreshes, selects and renders")
        finally:
            proc.kill()
            proc.wait()

    if sha256_file(str(source)) != src_hash:
        raise SystemExit("FAIL BHive: source image was modified during the run")


if __name__ == "__main__":
    main()

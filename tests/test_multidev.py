#!/usr/bin/env python3
"""Phase 01 gate: the storage driver picks one device and never touches another.

The old ATA driver addressed only the primary master and assumed every disk was
there. This test proves the multi-device driver instead:

  1. boot on primary master with a sentinel on secondary master: the boot
     device is selected, a file is created, read back, modified and read again,
     and the sentinel disk is byte-for-byte unchanged afterwards;
  2. boot on secondary master with no disk on primary: the driver finds the
     disk there, mounts the filesystem and the same operations work;
  3. the observed UTM topology - ATAPI CD on the primary channel, disk on the
     secondary - selects the disk and serves the filesystem;
  4. two disks that both carry a filesystem are refused as ambiguous instead of
     guessing and writing to the wrong one.

Every case runs against disposable copies of the populated image, never the
real one, and every sentinel starts from a fixed random seed so a failure is
reproducible. Exits 0 on success, 1 on failure.

Usage:  tests/test_multidev.py [image]
"""

from __future__ import annotations

import os
import random
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
IMAGE = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "mellivora.img")
BOOT_TIMEOUT = int(os.environ.get("MULTIDEV_TIMEOUT", "60"))

sys.path.insert(0, os.path.join(ROOT, "tools"))
from machine_profiles import qemu_args  # noqa: E402


def find_qemu() -> str:
    for c in ("qemu-system-x86_64", "qemu-system-i386"):
        p = subprocess.run(["sh", "-c", f"command -v {c}"],
                           capture_output=True, text=True)
        if p.returncode == 0 and p.stdout.strip():
            return p.stdout.strip()
    local = os.path.expanduser("~/.local/bin/qemu-system-x86_64")
    if os.access(local, os.X_OK):
        return local
    sys.exit("qemu-system-x86_64 not found")


class SerialConsole:
    def __init__(self, path: str, timeout: float = 10.0):
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                self.sock.connect(path)
                self.sock.settimeout(0.05)
                self.buf = bytearray()
                return
            except (FileNotFoundError, ConnectionRefusedError):
                time.sleep(0.05)
        sys.exit(f"could not connect to serial console at {path}")

    def pump(self) -> None:
        while True:
            try:
                chunk = self.sock.recv(65536)
            except (socket.timeout, OSError):
                return
            if not chunk:
                return
            self.buf.extend(chunk)

    def text(self) -> str:
        self.pump()
        return self.buf.decode("utf-8", "replace")

    def wait_for(self, marker: str, timeout: float, proc=None) -> bool:
        deadline = time.time() + timeout
        while time.time() < deadline:
            if marker in self.text():
                return True
            if proc is not None and proc.poll() is not None:
                return False
            time.sleep(0.05)
        return False

    def send_line(self, line: str) -> None:
        self.sock.sendall((line + "\n").encode())


FAILURES = []
CASES = 0


def check(name: str, cond: bool, detail: str = "") -> None:
    global CASES
    CASES += 1
    if cond:
        print(f"  PASS  {name}")
    else:
        print(f"  FAIL  {name}  {detail}")
        FAILURES.append(name)


def clone(src: str, dst: str) -> None:
    """Fast copy of a large raw image; APFS clonefile when available."""
    try:
        subprocess.run(["cp", "-c", src, dst], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    except (subprocess.CalledProcessError, OSError):
        shutil.copyfile(src, dst)


def make_sentinel(path: str, size_mb: int = 16) -> bytes:
    rng = random.Random(0x48424653)
    data = bytearray(rng.getrandbits(8) for _ in range(size_mb * 1024 * 1024))
    # A recognisable marker near the end, past the superblock LBA the boot scan
    # probes, so this disk is unambiguously not a filesystem.
    marker = b"SENTINEL-UNTOUCHED"
    data[-4096:-4096 + len(marker)] = marker
    with open(path, "wb") as f:
        f.write(data)
    return bytes(data)


def run_case(name: str, drives, commands, slots_expect, select_expect,
             expect_texts=(), reject_texts=(), sentinel=None) -> bytes | None:
    """Boot QEMU with the given -drive specs, run commands, assert.

    drives: list of extra -drive arguments placed after the machine flags.
    Returns the sentinel's bytes after the run when sentinel is a path, else None.
    """
    print(f"\n=== {name} ===")
    tmp = tempfile.mkdtemp(prefix="mellivora-multidev-")
    ser_path = os.path.join(tmp, "serial.sock")
    try:
        qemu = find_qemu()
        machine = qemu_args(audio="none")
        proc = subprocess.Popen(
            [qemu] + machine + list(drives) +
            ["-boot", "c", "-display", "none", "-no-reboot",
             "-serial", f"unix:{ser_path},server=on,wait=on"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        ser = None
        try:
            ser = SerialConsole(ser_path)
            if not ser.wait_for("MELLIVORA_BOOT_OK", BOOT_TIMEOUT, proc):
                check("boot reached the shell", False,
                      "MELLIVORA_BOOT_OK never appeared")
                return None
            time.sleep(0.3)
            boot_text = ser.text()

            check("slot map matches topology", slots_expect in boot_text,
                  f"wanted {slots_expect!r} in {boot_text!r}")
            check("boot device selected", select_expect in boot_text,
                  f"wanted {select_expect!r} in {boot_text!r}")

            cat_outputs = []
            for cmd in commands:
                mark = len(ser.text())
                ser.send_line(cmd)
                time.sleep(1.2)
                if cmd.startswith("cat "):
                    # Only output from the read command counts, never earlier
                    # echo commands that contain the expected payload.
                    cat_outputs.append(ser.text()[mark:])
            final_text = ser.text()
            if len(cat_outputs) == 2 and len(expect_texts) == 2:
                check("first read before append", expect_texts[0] in cat_outputs[0])
                check("second read retains both lines", all(w in cat_outputs[1] for w in expect_texts))
            for want in expect_texts:
                check(f"command output: {want!r}",
                      any(want in out for out in cat_outputs),
                      f"missing {want!r} from cat output")
            for index, out in enumerate(cat_outputs):
                check(f"cat {index + 1} completed without filesystem error",
                      "File not found" not in out and "CPU EXCEPTION" not in out,
                      repr(out))
            for bad in reject_texts:
                check(f"no unexpected output: {bad!r}", bad not in final_text,
                      f"found {bad!r}")
        finally:
            proc.kill()
            proc.wait()
        if sentinel is not None:
            with open(sentinel, "rb") as f:
                return f.read()
        return None
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    if not os.path.exists(IMAGE):
        sys.exit(f"image not found: {IMAGE} (run 'make full' first)")

    work = tempfile.mkdtemp(prefix="mellivora-multidev-work-")
    boot = os.path.join(work, "boot.img")
    boot2 = os.path.join(work, "boot2.img")
    sentinel = os.path.join(work, "sentinel.img")
    try:
        clone(IMAGE, boot)
        before = make_sentinel(sentinel)

        # 1. Sentinel untouched: boot on primary master, sentinel on secondary.
        after = run_case(
            "primary-master boot, secondary sentinel untouched",
            ["-drive", f"file={boot},format=raw,if=ide,index=0",
             "-drive", f"file={sentinel},format=raw,if=ide,index=2"],
            ["mkdir /mdprobe",
             "echo sentinel-probe-data > /mdprobe/note.txt",
             "cat /mdprobe/note.txt",
             "echo second-line >> /mdprobe/note.txt",
             "cat /mdprobe/note.txt"],
            slots_expect="ATA_SLOTS A-A-",
            select_expect="ATA_SELECT dev=0",
            expect_texts=("sentinel-probe-data", "second-line"),
            reject_texts=("CPU EXCEPTION", "ATA_AMBIGUOUS"),
            sentinel=sentinel)
        check("sentinel disk byte-for-byte unchanged", after == before,
              "the unrelated disk was modified")

        # 2. Disk on the secondary master only.
        clone(IMAGE, boot)
        run_case(
            "secondary-master boot, filesystem works",
            ["-drive", f"file={boot},format=raw,if=ide,index=2"],
            ["mkdir /mdprobe2",
             "echo sec-master-data > /mdprobe2/n.txt",
             "cat /mdprobe2/n.txt"],
            slots_expect="ATA_SLOTS --A-",
            select_expect="ATA_SELECT dev=2",
            expect_texts=("sec-master-data",),
            reject_texts=("CPU EXCEPTION", "ATA_AMBIGUOUS"))

        # 3. The observed UTM topology: ATAPI CD on primary, disk on secondary.
        clone(IMAGE, boot)
        run_case(
            "ATAPI on primary, disk on secondary (UTM topology)",
            ["-drive", "media=cdrom,if=ide,index=0",
             "-drive", f"file={boot},format=raw,if=ide,index=2"],
            ["echo cd-topology-data > /cdtop.txt",
             "cat /cdtop.txt"],
            slots_expect="ATA_SLOTS P-A-",
            select_expect="ATA_SELECT dev=2",
            expect_texts=("cd-topology-data",),
            reject_texts=("CPU EXCEPTION", "ATA_AMBIGUOUS"))

        # 4. Two disks that both hold a filesystem are refused.
        clone(IMAGE, boot)
        clone(IMAGE, boot2)
        run_case(
            "two filesystem disks refused as ambiguous",
            ["-drive", f"file={boot},format=raw,if=ide,index=0",
             "-drive", f"file={boot2},format=raw,if=ide,index=2"],
            [],
            slots_expect="ATA_SLOTS A-A-",
            select_expect="ATA_AMBIGUOUS",
            expect_texts=(),
            reject_texts=("CPU EXCEPTION", "ATA_SELECT dev="))
    finally:
        shutil.rmtree(work, ignore_errors=True)

    print()
    if FAILURES:
        print(f"FAIL  {len(FAILURES)} multi-device checks failed")
        return 1
    print(f"PASS  all {CASES} multi-device checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())

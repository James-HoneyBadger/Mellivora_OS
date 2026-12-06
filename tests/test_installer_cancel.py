#!/usr/bin/env python3
"""Verify installer refusal, disk selection and preservation of untouched sectors."""
from pathlib import Path
import hashlib
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "install" / "tools"))
from autoinstall import image_payload, image_written
from qemu_drive import Monitor, find_qemu
from machine_profiles import qemu_args

def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()

def case(iso, name, action, size):
    with tempfile.TemporaryDirectory(prefix="mv-install-cancel-") as directory:
        root = Path(directory)
        target = root / "target.img"
        with target.open("xb") as f:
            f.write(b"TEST DISK - KEEP ME" * 100)
            f.truncate(size * 1024 * 1024)
        before = digest(target)
        sock = root / "mon.sock"
        proc = subprocess.Popen([find_qemu()] + qemu_args() + [
            "-cdrom", str(iso), "-drive", f"file={target},format=raw,if=ide,cache=writethrough",
            "-boot", "d", "-display", "none", "-no-reboot",
            "-monitor", f"unix:{sock},server,nowait", "-serial", "null"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            mon = Monitor(str(sock))
            def await_text(marker):
                end = time.monotonic() + 45
                screen = ""
                while time.monotonic() < end and proc.poll() is None:
                    screen = mon.screen()
                    if marker in screen:
                        return screen
                    time.sleep(0.25)
                raise AssertionError(f"{name}: missing {marker!r}: {screen[-900:]}")
            screen = await_text("Install to which disk?")
            assert "BIOS drive 0x80" in screen, screen
            if action == "selection":
                mon.cmd("sendkey esc", 0.3)
            else:
                mon.send_text("1")
                if action == "small":
                    await_text("That disk is too small")
                    mon.cmd("sendkey esc", 0.3)
                else:
                    await_text("Type YES to continue")
                    if action == "escape":
                        mon.cmd("sendkey esc", 0.3)
                    else:
                        mon.send_text("no")
                        mon.cmd("sendkey ret", 0.3)
            await_text("Installation cancelled. No target sectors written.")
            await_text("Installer stopped.")
        finally:
            if proc.poll() is None:
                proc.kill()
            proc.wait()
        assert digest(target) == before, f"{name}: target modified"
        print(f"PASS {name}: target SHA-256 unchanged", flush=True)

def multi_disk(iso, required, payload_lba, payload_bytes):
    """Install to BIOS disk 0x81; prove disk 0x80 and the target tail survive."""
    with tempfile.TemporaryDirectory(prefix="mv-install-two-disk-") as directory:
        root = Path(directory)
        first, second = root / "first.img", root / "second.img"
        for path, marker in ((first, b"FIRST - KEEP"), (second, b"SECOND - TARGET")):
            with path.open("xb") as f:
                f.write(marker * 512)
                f.truncate((required + 32) * 1048576)
                f.seek(payload_bytes + 4096)
                f.write(marker * 64)
        original_first = digest(first)
        with second.open("rb") as f:
            f.seek(payload_bytes)
            original_tail = hashlib.file_digest(f, "sha256").hexdigest()
        sock = root / "mon.sock"
        proc = subprocess.Popen([find_qemu()] + qemu_args() + [
            "-cdrom", str(iso),
            "-drive", f"file={first},format=raw,if=ide,index=0,cache=writethrough",
            "-drive", f"file={second},format=raw,if=ide,index=1,cache=writethrough",
            "-boot", "d", "-display", "none", "-no-reboot",
            "-monitor", f"unix:{sock},server,nowait", "-serial", "null"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            mon = Monitor(str(sock))
            def await_text(marker, timeout=45):
                end = time.monotonic() + timeout
                screen = ""
                while time.monotonic() < end and proc.poll() is None:
                    screen = mon.screen()
                    if marker in screen:
                        return screen
                    if "Write failed" in screen or "Installer stopped" in screen:
                        break
                    time.sleep(0.4)
                raise AssertionError(f"two disks: missing {marker!r}: {screen[-900:]}")
            screen = await_text("Install to which disk?")
            assert "BIOS drive 0x80" in screen and "BIOS drive 0x81" in screen, screen
            mon.send_text("2")
            screen = await_text("Type YES to continue")
            assert "Target: BIOS drive 0x81" in screen, screen
            mon.send_text("yes")
            mon.cmd("sendkey ret", 0.3)
            await_text("Installation complete.", 180)
        finally:
            if proc.poll() is None:
                proc.kill()
            proc.wait()
        assert digest(first) == original_first, "unselected disk modified"
        assert image_written(str(iso), payload_lba, payload_bytes, str(second)), "wrong payload"
        with second.open("rb") as f:
            f.seek(payload_bytes)
            assert hashlib.file_digest(f, "sha256").hexdigest() == original_tail, "target tail modified"
        print("PASS install to second disk: first disk and target tail unchanged; payload exact", flush=True)


def main():
    iso = Path(sys.argv[1] if len(sys.argv) > 1 else ROOT / "mellivora.iso").resolve()
    if not iso.is_file():
        raise SystemExit("Build installer ISO first")
    payload_lba, payload_bytes = image_payload(str(iso))
    required = (payload_bytes + 1048575) // 1048576
    case(iso, "Escape at disk selection", "selection", required + 32)
    case(iso, "Escape at confirmation", "escape", required + 32)
    case(iso, "Explicit refusal", "no", required + 32)
    case(iso, "Undersized disk refusal", "small", max(1, required - 1))
    multi_disk(iso, required, payload_lba, payload_bytes)

if __name__ == "__main__":
    main()

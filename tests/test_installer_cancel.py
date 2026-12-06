#!/usr/bin/env python3
"""Verify that refusing the installer leaves synthetic target disks unchanged."""
from pathlib import Path
import hashlib
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "install" / "tools"))
from autoinstall import image_payload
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

def main():
    iso = Path(sys.argv[1] if len(sys.argv) > 1 else ROOT / "mellivora.iso").resolve()
    if not iso.is_file():
        raise SystemExit("Build installer ISO first")
    _, payload_bytes = image_payload(str(iso))
    required = (payload_bytes + 1048575) // 1048576
    case(iso, "Escape at disk selection", "selection", required + 32)
    case(iso, "Escape at confirmation", "escape", required + 32)
    case(iso, "Explicit refusal", "no", required + 32)
    case(iso, "Undersized disk refusal", "small", max(1, required - 1))

if __name__ == "__main__":
    main()

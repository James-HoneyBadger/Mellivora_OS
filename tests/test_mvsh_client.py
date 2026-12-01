#!/usr/bin/env python3
"""test_mvsh_client.py - Phase 02 validation matrix for the native client.

Boots a disposable guest, exports an /admin share, and exercises the host
Python client (tools/mvsh_client.py) against the real wire format:

  * correct credentials return command output
  * a wrong secret is refused at the handshake
  * a non-admin share refuses the console (status 4)
  * a long command's output is truncated with the status byte
  * a malformed frame drops that connection and the server recovers
  * two sequential sessions (reconnect) both work
  * the firewall is on: no rule -> refused, rule -> admitted

Everything runs on loopback (hostfwd to 127.0.0.1); the disposable image is
this worktree's mellivora.img, never the live VM's.
"""

from __future__ import annotations

import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
IMAGE = os.path.join(ROOT, "mellivora.img")
SERIAL = os.path.join(ROOT, "tools", "serial_console.py")
CLIENT = os.path.join(ROOT, "tools", "mvsh_client.py")

PASS = 0
FAIL = 0


def check(name, condition, detail=""):
    global PASS, FAIL
    if condition:
        PASS += 1
        print(f"  PASS  {name}")
    else:
        FAIL += 1
        print(f"  FAIL  {name} {detail}")


def find_qemu():
    return shutil.which("qemu-system-x86_64") or shutil.which("qemu-system-i386")


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def serial_probe(sock_path, command, wait_boot=False):
    cmd = [sys.executable, SERIAL, "--unix", sock_path, "--probe", command]
    if wait_boot:
        cmd.append("--wait-boot")
    return subprocess.run(cmd, capture_output=True, text=True, timeout=90)


def client(port, share, secret_file, command):
    return subprocess.run(
        [sys.executable, CLIENT, "--port", str(port), "--share", share,
         "--secret-file", secret_file, "--command", command],
        capture_output=True, text=True, timeout=30)


def raw_frame(port, payload: bytes):
    """Send a malformed frame and return nothing; the server should drop us."""
    with socket.create_connection(("127.0.0.1", port), timeout=5) as s:
        s.sendall(payload)
        time.sleep(0.5)


def main() -> int:
    if not os.path.exists(IMAGE):
        print("no mellivora.img; run 'make full' first")
        return 2

    host_port = free_port()
    work = tempfile.mkdtemp(prefix="mvsh-test-")
    sock_path = os.path.join(work, "serial.sock")
    secret_file = os.path.join(work, "secret.txt")
    with open(secret_file, "w") as f:
        f.write("s3cret")
    os.chmod(secret_file, 0o600)

    qemu = [find_qemu(),
            "-cpu", "qemu32,family=15,model=2,stepping=7,"
                    "model-id=Intel(R) Pentium(R) 4 CPU 2.40GHz",
            "-m", "512", "-machine", "pc",
            "-audiodev", "none,id=snd0", "-device", "AC97,audiodev=snd0",
            "-usb",
            "-netdev", f"user,id=net0,hostfwd=tcp:127.0.0.1:{host_port}-:4450",
            "-device", "rtl8139,netdev=net0",
            "-drive", f"file={IMAGE},format=raw,if=ide,cache=writethrough",
            "-boot", "c", "-display", "none", "-no-reboot",
            "-serial", f"unix:{sock_path},server=on,wait=on",
            "-monitor", "none"]
    proc = subprocess.Popen(qemu, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    try:
        serial_probe(sock_path, "dhcp", wait_boot=True)

        # Firewall: default inbound deny. Before a rule, the share port is
        # unreachable; the client times out rather than reaching a shell.
        before = client(host_port, "admin", secret_file, "uname")
        check("firewall blocks before a rule",
              before.returncode != 0 and "timed out" in before.stderr)

        serial_probe(sock_path, "net share /admin admin / s3cret")
        serial_probe(sock_path, "net share ro /docs nos3cret")
        serial_probe(sock_path, "net fw add tcp 4450")

        # Correct credentials.
        ok = client(host_port, "admin", secret_file, "uname -a")
        check("correct secret runs a command",
              ok.returncode == 0 and "Mellivora" in ok.stdout,
              f"rc={ok.returncode} out={ok.stdout!r} err={ok.stderr!r}")

        # Wrong secret: the AUTH frame's MAC is keyed with H = BLAKE2b(secret),
        # so a wrong secret fails the MAC check and the server drops the
        # connection before the proof is even compared (NETWORK.md: "a MAC
        # mismatch drops the connection"). The client must not authenticate.
        with open(os.path.join(work, "bad.txt"), "w") as f:
            f.write("wrongsecret")
        os.chmod(os.path.join(work, "bad.txt"), 0o600)
        bad = client(host_port, "admin", os.path.join(work, "bad.txt"), "uname")
        check("wrong secret is refused (MAC mismatch drops the connection)",
              bad.returncode != 0 and "Mellivora" not in bad.stdout,
              f"rc={bad.returncode} out={bad.stdout!r} err={bad.stderr!r}")

        # Non-admin share: handshake succeeds, console is refused (status 4).
        with open(os.path.join(work, "ro.txt"), "w") as f:
            f.write("nos3cret")
        os.chmod(os.path.join(work, "ro.txt"), 0o600)
        ro = client(host_port, "ro", os.path.join(work, "ro.txt"), "uname")
        check("non-admin share refuses the console",
              ro.returncode != 0
              and "not an administration share" in ro.stdout,
              f"rc={ro.returncode} out={ro.stdout!r}")

        # Truncated output: `tree /` is far larger than the 1200-byte cap.
        big = client(host_port, "admin", secret_file, "tree /")
        check("long output is truncated with the status",
              "truncated" in big.stdout,
              f"rc={big.returncode}")

        # Malformed frame drops the connection; the server survives.
        raw_frame(host_port, b"\x00" * 40)
        again = client(host_port, "admin", secret_file, "uname")
        check("server survives a malformed frame",
              again.returncode == 0 and "Mellivora" in again.stdout,
              f"rc={again.returncode}")

        # Reconnect: another sequential session.
        once_more = client(host_port, "admin", secret_file, "hello")
        check("reconnect works",
              once_more.returncode == 0 and "Hello, World!" in once_more.stdout,
              f"rc={once_more.returncode} out={once_more.stdout!r}")

    finally:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
        shutil.rmtree(work, ignore_errors=True)

    print()
    print(f"  {PASS} passed, {FAIL} failed")
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())

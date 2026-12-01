#!/usr/bin/env python3
"""serial_console.py - a host-side COM1 console for Mellivora in QEMU.

A thin, dependency-free read/write relay over the serial endpoint QEMU already
provides. This is *serial* access, not a network protocol: the bytes go over a
loopback Unix socket or a loopback TCP port, and the guest sees them on COM1.

Three ways to use it:

  attach to a running QEMU serial endpoint
      python3 tools/serial_console.py --tcp 127.0.0.1:4555
      python3 tools/serial_console.py --unix /tmp/mellivora.serial.sock

  launch QEMU headless and attach to it (one command, disposable image)
      python3 tools/serial_console.py --run mellivora.img

  non-interactive probe: send one command, print the output after it settles
      python3 tools/serial_console.py --tcp 127.0.0.1:4555 --probe "version"

The terminal is put in cbreak mode while interactive so backspace and line
editing work the way the guest's own editor expects; it is restored on exit.
Ctrl+C and Ctrl+D both leave the console. The relay never interprets guest
bytes - it only moves them - so there is nothing to desync from.

Loopback only: --tcp refuses a non-loopback host address, because this tool is
not a network service and a COM1 console must not be reachable from a LAN.
"""

from __future__ import annotations

import argparse
import os
import select
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

MACHINE_FLAGS = [
    "-cpu", "qemu32,family=15,model=2,stepping=7,model-id=Intel(R) Pentium(R) 4 CPU 2.40GHz",
    "-m", "512", "-machine", "pc",
    "-audiodev", "none,id=snd0",
    "-device", "AC97,audiodev=snd0",
    "-usb",
    "-netdev", "user,id=net0",
    "-device", "rtl8139,netdev=net0",
]


def find_qemu() -> str:
    qemu = shutil.which("qemu-system-x86_64") or shutil.which("qemu-system-i386")
    if not qemu:
        sys.exit("qemu-system-x86_64 not found on PATH")
    return qemu


def is_loopback(host: str) -> bool:
    try:
        return socket.inet_aton(host)[0] == 127
    except OSError:
        return host in ("localhost", "::1")


class Console:
    """Bidirectional relay between a socket and this terminal."""

    def __init__(self, sock: socket.socket):
        self.sock = sock
        self.sock.settimeout(0.05)
        self.running = True

    def interactive(self) -> int:
        fd = sys.stdin.fileno()
        restore = None
        try:
            import termios
            import tty
            old = termios.tcgetattr(fd)
            tty.setcbreak(fd)
            restore = lambda: termios.tcsetattr(fd, termios.TCSADRAIN, old)
        except (ImportError, OSError):
            pass

        def stop(*_):
            self.running = False

        signal.signal(signal.SIGINT, stop)
        signal.signal(signal.SIGTERM, stop)

        try:
            while self.running:
                readers, _, _ = select.select([self.sock, sys.stdin], [], [], 0.2)
                for r in readers:
                    if r is self.sock:
                        data = self.sock.recv(65536)
                        if not data:
                            self.running = False
                            break
                        sys.stdout.buffer.write(data)
                        sys.stdout.buffer.flush()
                    else:
                        data = os.read(fd, 4096)
                        if not data:
                            self.running = False
                            break
                        if b"\x04" in data:      # Ctrl+D leaves
                            self.running = False
                            break
                        self.sock.sendall(data)
        finally:
            if restore:
                restore()
        return 0

    def wait_for(self, marker: str, timeout: float) -> bool:
        deadline = time.time() + timeout
        buf = bytearray()
        while time.time() < deadline:
            try:
                data = self.sock.recv(65536)
                if data:
                    buf.extend(data)
                    if marker.encode() in buf:
                        return True
            except socket.timeout:
                pass
        return False

    def probe(self, command: str, settle: float = 2.0, wait_boot: bool = False) -> int:
        """Send one command line and print what follows.

        With wait_boot (the --run launcher) the console waits for the shell's
        SHELL_READY marker first; an attached console assumes the machine is
        already booted, because the marker has already scrolled past.
        """
        if wait_boot and not self.wait_for("SHELL_READY", 60.0):
            sys.exit("timed out waiting for the Mellivora shell")
        self.sock.sendall((command + "\n").encode())
        buf = bytearray()
        deadline = time.time() + settle
        while time.time() < deadline:
            try:
                data = self.sock.recv(65536)
                if data:
                    buf.extend(data)
                    deadline = time.time() + settle * 0.25
            except socket.timeout:
                pass
        sys.stdout.buffer.write(buf)
        sys.stdout.buffer.flush()
        return 0


def connect_tcp(host: str, port: int) -> socket.socket:
    if not is_loopback(host):
        sys.exit(f"--tcp host {host!r} is not loopback; refusing to expose COM1")
    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    deadline = time.time() + 15
    while time.time() < deadline:
        try:
            sock.connect((host, port))
            return sock
        except (ConnectionRefusedError, OSError):
            time.sleep(0.1)
    sys.exit(f"could not connect to {host}:{port} in 15 s")


def connect_unix(path: str) -> socket.socket:
    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    deadline = time.time() + 15
    while time.time() < deadline:
        try:
            sock.connect(path)
            return sock
        except (FileNotFoundError, ConnectionRefusedError):
            time.sleep(0.1)
    sys.exit(f"could not connect to unix socket {path} in 15 s")


def main() -> int:
    ap = argparse.ArgumentParser(description="Host-side COM1 console for Mellivora.")
    ap.add_argument("--tcp", metavar="HOST:PORT")
    ap.add_argument("--unix", metavar="PATH")
    ap.add_argument("--run", metavar="IMAGE", help="launch QEMU headless and attach")
    ap.add_argument("--hostfwd", action="append", default=[],
                    help="user-net forward HOST:PORT-GUEST:PORT (repeatable)")
    ap.add_argument("--probe", metavar="COMMAND", help="send one command and exit")
    ap.add_argument("--wait-boot", action="store_true",
                    help="wait for the SHELL_READY marker before --probe")
    args = ap.parse_args()

    if args.run:
        with tempfile.TemporaryDirectory(prefix="mellivora-console-") as tmp:
            sock_path = os.path.join(tmp, "serial.sock")
            mon_path = os.path.join(tmp, "mon.sock")
            netdev = "user,id=net0"
            for fwd in args.hostfwd:
                host, _, guest = fwd.partition(":")
                netdev += f",hostfwd=tcp:127.0.0.1:{host}-:{guest}"
            qemu = [find_qemu(), *MACHINE_FLAGS,
                    "-netdev", netdev, "-device", "rtl8139,netdev=net0",
                    "-drive", f"file={args.run},format=raw,if=ide,cache=writethrough",
                    "-boot", "c", "-display", "none", "-no-reboot",
                    "-serial", f"unix:{sock_path},server=on,wait=on",
                    "-monitor", f"unix:{mon_path},server,nowait"]
            proc = subprocess.Popen(qemu)
            sock = connect_unix(sock_path)
            try:
                if args.probe:
                    return Console(sock).probe(args.probe, wait_boot=True)
                return Console(sock).interactive()
            finally:
                sock.close()
                if proc.poll() is None:
                    proc.terminate()
                    try:
                        proc.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        proc.kill()
        return 0

    if args.tcp:
        host, _, port = args.tcp.rpartition(":")
        sock = connect_tcp(host, int(port))
    elif args.unix:
        sock = connect_unix(args.unix)
    else:
        ap.error("one of --tcp, --unix or --run is required")

    try:
        if args.probe:
            return Console(sock).probe(args.probe, wait_boot=args.wait_boot)
        return Console(sock).interactive()
    finally:
        sock.close()


if __name__ == "__main__":
    sys.exit(main())

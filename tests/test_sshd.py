#!/usr/bin/env python3
"""test_sshd.py - Phase 04 validation matrix for the native SSH-2 server.

Boots a disposable guest, provisions an authorized key through the console
(`ssh key add`), starts the server (`ssh start`) and opens the firewall, then
drives the real host OpenSSH client against 127.0.0.1:

  * default deny: with no authorized key, login is refused
  * a provisioned key authenticates and runs the exec allowlist
  * a wrong key is refused
  * an unauthorized command is refused with exit 127 on stderr
  * a wrong pinned host key is refused (host identification)
  * an interactive shell/PTY request is refused cleanly (no fake PTY)
  * two concurrent sessions both complete
  * malformed input, slot exhaustion and disconnects do not wedge the server

Everything runs on loopback (hostfwd to 127.0.0.1); the disposable image is
this worktree's mellivora.img, never the live VM's.
"""

from __future__ import annotations

import base64
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
IMAGE = os.path.join(ROOT, "mellivora.img")
SERIAL = os.path.join(ROOT, "tools", "serial_console.py")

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


def ssh(port, key_file, command, extra=(), known_hosts=None, timeout=25):
    args = ["ssh",
            "-i", key_file,
            "-o", "IdentitiesOnly=yes",
            "-o", "ConnectTimeout=10",
            "-o", f"StrictHostKeyChecking={'yes' if known_hosts else 'no'}",
            "-o", f"UserKnownHostsFile={known_hosts or '/dev/null'}",
            "-p", str(port),
            "test@127.0.0.1"]
    args.extend(extra)
    if command is not None:
        args.append(command)
    return subprocess.run(args, capture_output=True, text=True, timeout=timeout)


def gen_key(work):
    """Generate an ed25519 identity; return (priv_path, pub_hex64)."""
    priv = os.path.join(work, "id_ed25519")
    subprocess.run(["ssh-keygen", "-t", "ed25519", "-N", "", "-q", "-f", priv],
                   check=True, capture_output=True)
    with open(priv + ".pub") as f:
        blob_b64 = f.read().strip().split()[1]
    blob = base64.b64decode(blob_b64)
    # blob = string("ssh-ed25519") + string(pk32)
    pk32 = blob[-32:]
    return priv, pk32.hex()


def main() -> int:
    if not os.path.exists(IMAGE):
        print("no mellivora.img; run 'make full' first")
        return 2
    if not shutil.which("ssh") or not shutil.which("ssh-keygen"):
        print("ssh and ssh-keygen are required")
        return 2

    host_port = free_port()
    work = tempfile.mkdtemp(prefix="sshd-test-")
    sock_path = os.path.join(work, "serial.sock")
    priv, pub_hex = gen_key(work)

    qemu = [find_qemu(),
            "-cpu", "qemu32,family=15,model=2,stepping=7,"
                    "model-id=Intel(R) Pentium(R) 4 CPU 2.40GHz",
            "-m", "512", "-machine", "pc",
            "-audiodev", "none,id=snd0", "-device", "AC97,audiodev=snd0",
            "-usb",
            "-netdev", f"user,id=net0,hostfwd=tcp:127.0.0.1:{host_port}-:22",
            "-device", "rtl8139,netdev=net0",
            "-drive", f"file={IMAGE},format=raw,if=ide,cache=writethrough",
            "-boot", "c", "-display", "none", "-no-reboot",
            "-serial", f"unix:{sock_path},server=on,wait=on",
            "-monitor", "none"]
    proc = subprocess.Popen(qemu, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    try:
        serial_probe(sock_path, "ssh start", wait_boot=True)
        serial_probe(sock_path, "net fw add tcp 22")

        # Default deny: no key provisioned yet.
        denied = ssh(host_port, priv, "uname")
        check("no authorized key is refused (default deny)",
              denied.returncode != 0 and "Mellivora" not in denied.stdout,
              f"rc={denied.returncode} out={denied.stdout!r}")

        # Provision the key and authenticate.
        serial_probe(sock_path, f"ssh key add {pub_hex}")
        ok = ssh(host_port, priv, "uname")
        check("provisioned key authenticates and runs exec",
              ok.returncode == 0 and "Mellivora" in ok.stdout,
              f"rc={ok.returncode} out={ok.stdout!r} err={ok.stderr!r}")

        echo = ssh(host_port, priv, "echo hello ssh")
        check("echo returns its argument",
              echo.returncode == 0 and "hello ssh" in echo.stdout,
              f"rc={echo.returncode} out={echo.stdout!r}")

        # Unauthorized command: allowlist only; the denial is truthful — it
        # lands on stderr with exit 127, not on stdout.
        bad = ssh(host_port, priv, "cat /etc/passwd")
        check("unauthorized command is refused with exit 127 on stderr",
              bad.returncode == 127
              and "command not permitted" in bad.stderr
              and "command not permitted" not in bad.stdout,
              f"rc={bad.returncode} out={bad.stdout!r} err={bad.stderr!r}")

        # Interactive shell and PTY are refused cleanly (no PTY abstraction
        # exists in Mellivora), instead of hanging or faking a terminal.
        shell = ssh(host_port, priv, None, extra=("-T",))
        check("interactive shell request is refused cleanly",
              shell.returncode != 0 and "shell request failed" in shell.stderr,
              f"rc={shell.returncode} out={shell.stdout!r} err={shell.stderr!r}")

        # A different key is not authorized.
        priv2 = os.path.join(work, "id_other")
        subprocess.run(["ssh-keygen", "-t", "ed25519", "-N", "", "-q",
                        "-f", priv2], check=True, capture_output=True)
        wrong = ssh(host_port, priv2, "uname")
        check("a different key is refused",
              wrong.returncode != 0 and "Mellivora" not in wrong.stdout,
              f"rc={wrong.returncode} out={wrong.stdout!r}")

        # Wrong pinned host key: pin the identity key (which is not the host
        # key) and enforce strict checking.
        known_hosts = os.path.join(work, "known_hosts")
        with open(priv + ".pub") as f:
            pub_line = f.read().strip().split()
        with open(known_hosts, "w") as f:
            f.write(f"[127.0.0.1]:{host_port} {pub_line[0]} {pub_line[1]}\n")
        whk = ssh(host_port, priv, "uname", known_hosts=known_hosts)
        check("a wrong pinned host key is refused",
              whk.returncode != 0 and "Mellivora" not in whk.stdout,
              f"rc={whk.returncode} out={whk.stdout!r} err={whk.stderr!r}")

        # Two concurrent sessions both complete.
        results = {}
        def run_session(tag, cmd):
            results[tag] = ssh(host_port, priv, cmd)
        t1 = threading.Thread(target=run_session, args=("a", "uname"))
        t2 = threading.Thread(target=run_session, args=("b", "ver"))
        t1.start(); t2.start(); t1.join(); t2.join()
        check("concurrent session A completes",
              results["a"].returncode == 0 and "Mellivora" in results["a"].stdout,
              f"rc={results['a'].returncode} out={results['a'].stdout!r}")
        check("concurrent session B completes",
              results["b"].returncode == 0 and "Mellivora" in results["b"].stdout,
              f"rc={results['b'].returncode} out={results['b'].stdout!r}")

        # A malformed handshake (an over-long version line without a newline)
        # must not wedge the server.
        raw = socket.create_connection(("127.0.0.1", host_port), timeout=5)
        raw.sendall(b"SSH-2.0-" + b"A" * 300)
        raw.close()

        # Resource exhaustion: hold every session slot (SSH_MAX_SESS = 4) with
        # a half-finished handshake, confirm a new connection is refused rather
        # than wedging the server, then release the slots and confirm it
        # recovers.
        holders = []
        for _ in range(4):
            h = socket.create_connection(("127.0.0.1", host_port), timeout=5)
            h.sendall(b"SSH-2.0-hold-slot\r\n")
            holders.append(h)
        time.sleep(0.6)
        full = ssh(host_port, priv, "uname")
        check("server refuses a connection when all session slots are held",
              full.returncode != 0 and "Mellivora" not in full.stdout,
              f"rc={full.returncode} out={full.stdout!r} err={full.stderr!r}")
        for h in holders:
            h.close()
        time.sleep(1.0)

        # Reconnect after the burst.
        again = ssh(host_port, priv, "uname")
        check("server recovers after held slots are released",
              again.returncode == 0 and "Mellivora" in again.stdout,
              f"rc={again.returncode} out={again.stdout!r}")

    finally:
        # Leave no authorized key behind: this image is reused by later runs,
        # and `ssh key add` persists to the Sett. Without this the key list
        # fills up (SSH_AUTH_MAX_KEYS) and every later run fails to provision.
        try:
            serial_probe(sock_path, "ssh key clear", wait_boot=False)
        except Exception:
            pass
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

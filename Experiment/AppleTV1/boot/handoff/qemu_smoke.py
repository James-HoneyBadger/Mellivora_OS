#!/usr/bin/env python3
"""Run a guarded native kernel handoff with synthetic firmware in diskless QEMU."""
# SPDX-License-Identifier: GPL-3.0-only
import argparse
import json
from pathlib import Path
import re
import socket
import struct
import subprocess
import tempfile
import time

HERE = Path(__file__).resolve().parent
ACK_ADDR = 0x007F0044
ACK = 0x4B4F3156
FB = 0x10000000


def build_firmware(work, macho, cc, ld):
    if (not 4096 <= len(macho) < 20 * 1024 * 1024 or len(macho) % 4096 or
            macho[:4] != b"\xce\xfa\xed\xfe"):
        raise ValueError("expected page-aligned static i386 Mach-O handoff")
    image_end = 0x100000 + len(macho)
    # The synthetic hardware has 256 MiB of RAM and a RAM-backed test
    # framebuffer above that ceiling; harness/args/map live in reserved RAM.
    ranges = [(0, 0, 0x100000), (2, 0x100000, image_end),
              (7, image_end, 0x0C000000),
              (0, 0x0C000000, 0x10000000)]
    efi_map = b"".join(struct.pack("<IIQQQQQ", kind, 0, lo, 0,
                                  (hi - lo) // 4096, 0, 0)
                       for kind, lo, hi in ranges)
    args = bytearray(1128)
    struct.pack_into("<HH", args, 0, 4, 1)
    struct.pack_into("<4I", args, 1028, 0x0F002000, len(efi_map), 48, 1)
    struct.pack_into("<6I", args, 1044, FB, 2, 672 * 4, 640, 480, 32)
    struct.pack_into("<2I", args, 1076, 0x100000, len(macho))
    args[1096] = 32
    for name, data in (("args.bin", args), ("map.bin", efi_map), ("macho.bin", macho)):
        (work / name).write_bytes(data)
    subprocess.run([cc, "-m32", "-c", str(HERE / "smoke.S"), "-o", "smoke.o"],
                   cwd=work, check=True)
    subprocess.run([ld, "-m", "elf_i386", "--build-id=none", "-T",
                    str(HERE / "smoke.ld"), "-o", "smoke.elf", "smoke.o"],
                   cwd=work, check=True)


def qmp_command(stream, command, arguments=None):
    request = {"execute": command}
    if arguments:
        request["arguments"] = arguments
    stream.write((json.dumps(request) + "\n").encode())
    while True:
        line = stream.readline()
        if not line:
            raise RuntimeError("QMP disconnected")
        response = json.loads(line)
        if "error" in response:
            raise RuntimeError(response["error"])
        if "return" in response:
            return response["return"]


def peek(stream, addr):
    output = qmp_command(stream, "human-monitor-command",
                         {"command-line": f"xp /1wx {addr:#x}"})
    match = re.search(r":\s+(0x[0-9a-fA-F]+)", output)
    if not match:
        raise RuntimeError(f"unrecognized monitor result: {output}")
    return int(match.group(1), 16)


def run(work, qemu, timeout):
    sock_path = work / "qmp.sock"
    # No disk, network, USB media, or real hardware access. The framebuffer
    # is ordinary guest memory, not the NVIDIA GPU on a physical Apple TV.
    with (work / "qemu.log").open("wb") as log:
        proc = subprocess.Popen(
            [qemu, "-machine", "pc,accel=tcg", "-cpu", "qemu32", "-m", "320",
             "-kernel", str(work / "smoke.elf"), "-display", "none",
             "-serial", "none", "-monitor", "none", "-nic", "none",
             "-no-reboot", "-no-shutdown", "-qmp", f"unix:{sock_path},server=on,wait=off"],
            stdout=log, stderr=log)
        try:
            deadline = time.monotonic() + timeout
            client = socket.socket(socket.AF_UNIX)
            while True:
                if proc.poll() is not None:
                    raise RuntimeError("QEMU exited before QMP: " +
                                       (work / "qemu.log").read_text(errors="replace"))
                try:
                    client.connect(str(sock_path))
                    break
                except (FileNotFoundError, ConnectionRefusedError):
                    if time.monotonic() >= deadline:
                        raise RuntimeError("QMP startup timed out")
                    time.sleep(0.1)
            with client, client.makefile("rwb", buffering=0) as stream:
                client.settimeout(3)
                greeting = json.loads(stream.readline())
                if "QMP" not in greeting:
                    raise RuntimeError("invalid QMP greeting")
                qmp_command(stream, "qmp_capabilities")
                while time.monotonic() < deadline:
                    if peek(stream, ACK_ADDR) == ACK:
                        if (peek(stream, FB) != 0x0000A000 or
                                peek(stream, 0x007F000C) != 1 or
                                peek(stream, 0x00800000) != 0x5241564D or
                                peek(stream, 0x00100000) != 0x564D08EB):
                            # ACK precedes stripe; allow the kernel to finish.
                            time.sleep(0.1)
                            continue
                        print("PASS: relocated trampoline, actual kernel guard ACK, HDMI stripe, live archive")
                        return
                    time.sleep(0.1)
                raise RuntimeError(
                    f"handoff ACK not seen: ack={peek(stream, ACK_ADDR):#x} "
                    f"framebuffer={peek(stream, FB):#x}")
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("macho", type=Path)
    p.add_argument("--qemu", default="qemu-system-i386")
    p.add_argument("--cc", default="gcc")
    p.add_argument("--ld", default="ld")
    p.add_argument("--timeout", type=int, default=30)
    a = p.parse_args()
    if not a.macho.is_file() or a.macho.stat().st_size > 20 * 1024 * 1024:
        p.exit(1, "FAIL: expected handoff Mach-O regular file within size limit\n")
    try:
        with tempfile.TemporaryDirectory(prefix="atv-smoke-") as tmp:
            work = Path(tmp)
            build_firmware(work, a.macho.read_bytes(), a.cc, a.ld)
            run(work, a.qemu, a.timeout)
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        p.exit(1, f"FAIL: {error}\n")


if __name__ == "__main__":
    main()

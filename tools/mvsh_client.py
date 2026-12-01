#!/usr/bin/env python3
"""mvsh_client.py - a minimal host client for Mellivora's native share protocol.

Speaks the documented MVSH wire format (docs/spec/NETWORK.md section 4.1 and
kernel/share.inc): a 16-byte header, a payload, and - after the handshake - a
16-byte BLAKE2b MAC. This client only does what Phase 02 needs: open a session
on an /admin share and run one remote console command at a time, either as a
one-shot probe or an interactive line loop.

The protocol authenticates the client with a challenge-response over
H = BLAKE2b(secret) and integrity-protects every message after the handshake
with a keyed MAC. It does NOT encrypt the payload: confidentiality is not
claimed here, and the client refuses to run against anything but a loopback
address because the native protocol is not a LAN-facing transport.

Secrets are never accepted on the command line (shell history and `ps` would
see them). They come from an interactive prompt, or from a file that must be
mode 0600. No default credentials exist.
"""

from __future__ import annotations

import argparse
import getpass
import hashlib
import os
import socket
import stat
import sys

SH_MAGIC = 0x4853564D
SH_NAME_LEN = 16
SH_HDR_LEN = 16
SH_MAC_LEN = 16
SH_KEY_LEN = 32

SH_MSG_HELLO = 0x01
SH_MSG_CHALLENGE = 0x02
SH_MSG_AUTH = 0x03
SH_MSG_OK = 0x04
SH_MSG_DENY = 0x05
SH_MSG_CONSOLE = 0x1A

# remote.inc reply statuses
RC_ST_OK = 0
RC_ST_TRUNC = 1
RC_ST_BUSY = 2
RC_ST_TOOLONG = 3
RC_ST_DENIED = 4

NO_MAC_TYPES = frozenset(
    (SH_MSG_HELLO, SH_MSG_CHALLENGE, SH_MSG_DENY, 0x10, 0x16, 0x17))

DENY_REASONS = {
    1: "no such share",
    2: "bad proof",
    3: "read-only",
    4: "no such account",
    5: "no such service",
}


def h(data: bytes, size: int) -> bytes:
    return hashlib.blake2b(data, digest_size=size).digest()


def frame_mac(key: bytes, header_payload: bytes) -> bytes:
    inner = h(header_payload, SH_KEY_LEN)
    return h(key + inner, SH_MAC_LEN)


def make_header(mtype: int, seq: int, length: int) -> bytes:
    return (SH_MAGIC.to_bytes(4, "little")
            + bytes((1, mtype))
            + b"\x00\x00"
            + seq.to_bytes(4, "little")
            + length.to_bytes(4, "little"))


def is_loopback(host: str) -> bool:
    try:
        return socket.inet_aton(host)[0] == 127
    except OSError:
        return host in ("localhost", "::1")


class MVSHClient:
    def __init__(self, host: str, port: int, share: str, secret: bytes,
                 timeout: float = 5.0):
        if not is_loopback(host):
            raise SystemExit(
                f"refusing host {host!r}: the native protocol is loopback-only")
        self.host = host
        self.port = port
        self.share = share.encode("ascii", "replace")[:SH_NAME_LEN - 1]
        self.secret = secret
        self.timeout = timeout
        self.sock: socket.socket | None = None
        self.seq = 0
        self.session_key = b""

    def _connect(self) -> None:
        self.sock = socket.create_connection((self.host, self.port),
                                             timeout=self.timeout)

    def _send(self, mtype: int, seq: int, payload: bytes, key: bytes) -> None:
        assert self.sock is not None
        body = make_header(mtype, seq, len(payload)) + payload
        if key:
            body += frame_mac(key, make_header(mtype, seq, len(payload)) + payload)
        self.sock.sendall(body)

    def _recv_exact(self, n: int) -> bytes:
        assert self.sock is not None
        buf = bytearray()
        while len(buf) < n:
            chunk = self.sock.recv(n - len(buf))
            if not chunk:
                raise ConnectionError("peer closed the connection")
            buf.extend(chunk)
        return bytes(buf)

    def _recv_message(self) -> tuple[int, int, bytes]:
        assert self.sock is not None
        header = self._recv_exact(SH_HDR_LEN)
        magic = int.from_bytes(header[0:4], "little")
        if magic != SH_MAGIC:
            raise ConnectionError("bad magic in reply")
        version = header[4]
        if version != 1:
            raise ConnectionError("unsupported protocol version")
        mtype = header[5]
        seq = int.from_bytes(header[8:12], "little")
        length = int.from_bytes(header[12:16], "little")
        payload = self._recv_exact(length)
        if mtype not in NO_MAC_TYPES:
            mac = self._recv_exact(SH_MAC_LEN)
            expected = frame_mac(self.session_key or self.h(self.secret),
                                 header + payload)
            if mac != expected:
                raise ConnectionError("MAC mismatch: connection compromised or desynced")
        return mtype, seq, payload

    @staticmethod
    def h(secret: bytes) -> bytes:
        return h(secret, SH_KEY_LEN)

    def handshake(self) -> None:
        self._connect()
        # HELLO: share name, NUL-padded to a fixed 16 bytes, no MAC.
        self._send(SH_MSG_HELLO, 0, self.share.ljust(SH_NAME_LEN, b"\x00"), b"")
        mtype, _seq, payload = self._recv_message()
        if mtype != SH_MSG_CHALLENGE or len(payload) < 16:
            raise ConnectionError("expected CHALLENGE")
        nonce = payload[:16]

        hh = self.h(self.secret)
        proof = h(hh + nonce, SH_KEY_LEN)[:SH_MAC_LEN]
        self._send(SH_MSG_AUTH, 0, proof, hh)
        mtype, _seq, payload = self._recv_message()
        if mtype == SH_MSG_DENY:
            reason = payload[0] if payload else 0
            raise PermissionError(
                "server denied the session: "
                + DENY_REASONS.get(reason, f"reason {reason}"))
        if mtype != SH_MSG_OK:
            raise ConnectionError("expected OK")

        self.session_key = h(hh + nonce + b"MVSH-K\x00", SH_KEY_LEN)

    def console(self, command: str) -> tuple[int, str]:
        assert self.sock is not None
        self.seq += 1
        payload = command.encode("utf-8", "replace")
        self._send(SH_MSG_CONSOLE, self.seq, payload, self.session_key)
        mtype, seq, reply = self._recv_message()
        if mtype != SH_MSG_CONSOLE:
            raise ConnectionError("expected CONSOLE reply")
        if seq != self.seq:
            raise ConnectionError("reply sequence does not match request")
        if not reply:
            raise ConnectionError("empty console reply")
        status = reply[0]
        return status, reply[1:].decode("utf-8", "replace")

    def close(self) -> None:
        if self.sock:
            self.sock.close()
            self.sock = None


def read_secret(args) -> bytes:
    if args.secret_file:
        path = os.path.abspath(args.secret_file)
        mode = os.stat(path).st_mode
        if mode & 0o077:
            raise SystemExit(
                f"secret file {path} is readable by group/other; chmod 600 it")
        with open(path, "rb") as f:
            data = f.read()
        return data.rstrip(b"\r\n")
    return getpass.getpass("share secret: ").encode()


def main() -> int:
    ap = argparse.ArgumentParser(description="Mellivora native share-protocol client.")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=14450)
    ap.add_argument("--share", default="admin")
    ap.add_argument("--secret-file", metavar="PATH")
    ap.add_argument("--timeout", type=float, default=5.0)
    ap.add_argument("--command", metavar="CMD", help="one-shot probe; default interactive")
    args = ap.parse_args()

    secret = read_secret(args)
    client = MVSHClient(args.host, args.port, args.share, secret, args.timeout)
    try:
        client.handshake()
    except PermissionError as exc:
        print(f"denied: {exc}", file=sys.stderr)
        return 1
    except (ConnectionError, OSError, TimeoutError) as exc:
        print(f"transport: {exc}", file=sys.stderr)
        return 2

    if args.command:
        try:
            status, out = client.console(args.command)
        except (ConnectionError, OSError, TimeoutError) as exc:
            print(f"transport: {exc}", file=sys.stderr)
            return 2
        sys.stdout.write(out)
        if out and not out.endswith("\n"):
            sys.stdout.write("\n")
        if status == RC_ST_TRUNC:
            print("(output truncated)")
        elif status == RC_ST_BUSY:
            print("remote: the machine is running another command")
        elif status == RC_ST_TOOLONG:
            print("remote: the command is too long")
        elif status == RC_ST_DENIED:
            print("remote: that share is not an administration share")
        client.close()
        return 0 if status == RC_ST_OK else 3

    # Interactive line mode.
    try:
        while True:
            try:
                line = input("remote:/> ")
            except (EOFError, KeyboardInterrupt):
                print()
                break
            if not line or line.strip() == "exit":
                break
            try:
                status, out = client.console(line)
            except (ConnectionError, OSError, TimeoutError) as exc:
                print(f"transport: {exc}", file=sys.stderr)
                break
            sys.stdout.write(out)
            if out and not out.endswith("\n"):
                sys.stdout.write("\n")
            if status == RC_ST_TRUNC:
                print("(output truncated)")
            elif status == RC_ST_BUSY:
                print("remote: the machine is running another command")
            elif status == RC_ST_DENIED:
                print("remote: that share is not an administration share")
    finally:
        client.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())

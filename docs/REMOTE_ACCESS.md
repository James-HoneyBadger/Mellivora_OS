# Mellivora remote access — architecture note

Four distinct access paths, named precisely so "serial", "native protocol",
"host bridge" and "guest-native SSH" are never conflated.

## 1. Serial (COM1)

- Transport: QEMU's serial character device — a loopback Unix socket
  (`tools/qemu_drive.py`, `tools/serial_console.py --run`) or a loopback TCP
  endpoint (`make run-serial`, `-serial tcp:127.0.0.1:4555,server=on,wait=off`).
- What it is: the machine's COM1 console. The guest sees bytes on COM1 exactly
  as if a physical serial terminal were attached; there is no protocol and no
  authentication — physical serial is the trust boundary.
- Host utility: `tools/serial_console.py` (attach `--tcp`/`--unix`, or launch
  `--run`, or non-interactive `--probe`). Run targets: `make console`,
  `make console-attach`.
- Security: loopback only. The tool refuses a non-127/8 `--tcp` host.
- Limits: what the console shows is what you get — shell builtin output goes to
  the VGA framebuffer, while ring-3 program output (`SYS_PRINT`) reaches both
  VGA and serial. The boot log, selftests and program output are on serial;
  the `Lair:/>` prompt and `dir`/`version` builtins are VGA-only.

## 2. Native protocol (MVSH)

- Transport: TCP, the Mellivora share protocol (`kernel/share.inc`,
  `docs/spec/NETWORK.md` §4.1).
- Authentication: challenge-response over `H = BLAKE2b(secret)`, with a
  per-connection session key and a keyed MAC on every message after the
  handshake. The secret never crosses the wire.
- Remote command: the `CONSOLE` request (`kernel/remote.inc`) queues one
  command line; the idle local shell executes it and the captured output is
  returned. Authority is the `/admin` share flag, so a console session runs as
  SYSTEM — the documented gap (§6.1). One command at a time; output capped at
  1 200 bytes.
- In-guest client: `net console HOST SHARE SECRET [COMMAND]`.
- Host client: Phase 02 (`tools/mvsh_client.py`) — loopback only, explicit
  credential input, not for LAN exposure.

## 3. Host SSH bridge (if built)

- An OpenSSH forced-command on the **host** that pipes one command into the
  native-protocol client or the serial console. Explicitly a *bridge*: the SSH
  terminates on the host, not in the guest. Never claim this is guest-native.

## 4. Guest-native SSH (target, phases 03–05)

- An SSH-2 server running **inside** Mellivora, evaluated for feasibility
  against the actual C runtime, process model, entropy and filesystem. Not
  started until the Phase 03 go/no-go gate passes; listener default-off,
  loopback-only, public-key-only initial scope.

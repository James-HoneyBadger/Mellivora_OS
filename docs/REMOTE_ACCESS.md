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

## 4. Guest-native SSH (implemented, phases 03–05)

An SSH-2 server running **inside** Mellivora (`kernel/sshd.inc`), distinct from
the host bridge: the SSH transport terminates in the guest, on the guest's own
TCP stack. This is not a tunnel, not a bridge, and not a POSIX login.

- **Algorithms:** KEX `curve25519-sha256` (RFC 8731), host key `ssh-ed25519`
  (RFC 8709, derived from a persisted Sett seed), cipher
  `chacha20-poly1305@openssh.com`. No RSA, no NIST P-curves, no AES-CBC, no
  SHA-1, no password auth.
- **Transport:** native TCP on guest port 22, implemented as a polled
  single-pass server like the share server, with per-session key material and
  KEX state. No strict-KEX extension offered.
- **Authentication:** public-key only (`ssh-ed25519`). Authorized keys are
  32-byte Ed25519 public keys stored in the Sett value
  `\Registry\Machine\System\Ssh\AuthorizedKeys`, provisioned and revoked from
  the console. Default-deny: with no keys, every login is refused.
- **Authorization:** an authenticated key may run a fixed command allowlist —
  `uname`, `ver`, `help`, `echo <text>`. Anything else returns
  "command not permitted" with exit 127. The command never enters the local
  shell and does not share its cwd or identity; this is strictly more isolated
  than the MVSH console (which runs as SYSTEM).
- **Interactive shell/PTY:** **not supported.** Mellivora has no PTY/session
  abstraction, so the server refuses `pty-req`/`shell`/`env`/`signal` with
  `SSH_MSG_CHANNEL_FAILURE` instead of faking a terminal. An interactive
  `ssh user@host` fails cleanly; `ssh user@host command` is the supported form.
- **Listener:** default-off. It starts only with `ssh start`, refuses to start
  without the crypto module, and stops with `ssh stop` (closing the listener
  and every active session). The firewall is default-deny: opening the port is
  a separate, explicit `net fw add tcp 22`.
- **Scope:** non-interactive exec on loopback is the validated use.
  Forwarding, agent forwarding, SFTP/SCP and password authentication are out
  of scope unless separately approved.

### Console commands

```
ssh start            # enable the listener (requires the crypto module)
ssh stop             # disable it and drop every session
ssh status           # running / off
ssh key add <64hex>  # authorize one Ed25519 public key (persisted)
ssh key list         # show the count and each key as 64 hex digits
ssh key clear        # revoke every key (back to default deny)
```

### Host setup (loopback only)

The guest is reached through QEMU user-mode port forwarding, so the service is
never exposed beyond the host's loopback:

```
qemu-system-x86_64 ... \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:2222-:22 \
  -device rtl8139,netdev=net0 ...
```

Then on the console: `ssh start`, `net fw add tcp 22`, `ssh key add <keyhex>`.
On the host:

```
ssh-keygen -t ed25519 -f ~/.ssh/mellivora_test
# add ~/.ssh/mellivora_test.pub's last 32 raw bytes as 64 hex digits
ssh -i ~/.ssh/mellivora_test -p 2222 test@127.0.0.1 uname
```

The username is not checked; possession of an authorized key is the identity.

### Key rotation and rollback

- **Rotate:** `ssh key add <newhex>` to add a key, then `ssh key clear` and
  re-add only the keys still trusted — or leave several keys authorized and
  prune the list with `clear` + `add` as a unit.
- **Revoke everything:** `ssh key clear` (immediate, persisted).
- **Rollback:** revert the kernel commit (or `git checkout` the previous
  `kernel/sshd.inc` build) and rebuild; the Sett key list and the persisted
  host-key seed survive a kernel rollback. To also forget keys and the host-key
  seed, delete the Sett values under `\Registry\Machine\System\Ssh`.
- **Never** enable the listener by default or forward it beyond 127.0.0.1.

Validation: `python3 tests/test_sshd.py` (10 cases, loopback, disposable
image) and `tests/test_mvsh_client.py` (7/7) cover the paths above; see
`REMOTE_ACCESS_PROGRESS.md` for the full evidence and remaining limitations.

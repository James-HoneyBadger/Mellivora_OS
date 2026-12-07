# Mellivora remote access — development journal

Isolated branch: `dev/remote-access-ssh` (worktree `/Users/daddy/Mellivora_OS-remote-access`).
Main worktree and its running QEMU VM are never modified by this work.

Scope per `docs/ai-prompts/remote-access-ssh/00-KICKOFF.md`: prove host→guest remote
command execution with existing facilities, then evaluate and (only if feasible and
adequately secured) implement native SSH-2 interoperability. All work experimental;
nothing merged/pushed/published without maintainer approval.

## Terminology (used consistently)

- **Serial** — COM1 console over a QEMU serial endpoint (Unix socket or TCP 127.0.0.1).
- **Native protocol** — the Mellivora share protocol (`MVSH`, `kernel/share.inc`).
- **Host SSH bridge** — an OpenSSH forced-command bridge on the host (never guest-native).
- **Guest-native SSH** — an SSH-2 server running inside Mellivora.

## Environment / toolchain baseline

| Item | Value |
|---|---|
| Host | macOS 27.3 (arm64, MacStudioM5Max), Darwin xnu 13432 |
| NASM | 2.16.03 |
| QEMU | qemu-system-x86_64 10.0.3 |
| C compiler (guest) | i686-elf-gcc 16.1.0 |
| C linker (guest) | i686-elf-ld 2.46 (GNU Binutils 2.46.0.20260210) |
| objcopy / readelf | i686-elf-objcopy 2.46 / i686-elf-readelf 2.46 |
| Python (host tools) | 3.13.6 |
| make | GNU Make 3.81 |

Branch base: `f97d162` (Adopt HBCS 1.0 community conduct standard), plus one local
commit `253eaee` porting the main worktree's Phase 01 build/CI fixes so the branch
builds and boots green on Apple Silicon.

## Phase 01 — baseline and serial

Status: **complete — gate PASS**.

### Baseline

- `make full` builds in the isolated worktree (its own `mellivora.img`, isolated from the live VM).
- Boot marker `MELLIVORA_BOOT_OK`, `SHELL_READY` observed via serial.
- Existing serial facilities: `make run-serial` (TCP 127.0.0.1:4555) and
  `tools/qemu_drive.py` (Unix-socket test driver). Both drive COM1.
- New host utility `tools/serial_console.py` (attach / launch / probe) and
  Make targets `console`, `console-attach`; loopback-only, refuses non-127/8 `--tcp`.

### Decisions

- Serial endpoint bound to loopback only; no listener on LAN/internet.
- Host console utility is a thin read/write relay over the existing QEMU serial
  endpoint (Unix socket or TCP), not a new transport.
- Testing uses this worktree's disposable image; the live VM (main worktree
  `mellivora.img`, PID 70990) is not copied, locked, or restarted.

### Evidence (this host, disposable worktree image)

`make full` → 386 files populated, exit 0.

`python3 tools/serial_console.py --run mellivora.img --probe "uname -a"`:
```
uname -aMellivora honeybadger 3.0.0 #1 SMP i686 i686
```
`--probe "hello"`:
```
helloHello, World! Welcome to Mellivora OS!
This program is running in 32-bit protected mode.
```
`--probe "tree /docs"` → full directory listing (bin/ games/ Burrows/ samples/ docs/ lib/ …).

Reconnect over `-serial tcp:127.0.0.1:4555` (3 sequential `--tcp` connections
to one running headless guest) each returned output: `uname -a`, `hello`,
`uname`. `--run` terminates the guest on exit (cleanup). Live VM PID 70990
confirmed still running and untouched after all tests.

### Gate result

**PASS.** COM1 command execution proven with a disposable image; boot marker,
version (`uname -a`) and directory listing (`tree`) observed on serial; reconnect
and bounded cleanup verified; live VM unaffected. Serial ≠ native SSH, and is
documented as such in `docs/REMOTE_ACCESS.md`.

## Phase 02 — native protocol client

Status: **complete — gate PASS**.

### What was built

- `tools/mvsh_client.py` — a minimal, stdlib-only Python host client for the
  documented MVSH share protocol: HELLO→CHALLENGE→AUTH→OK handshake
  (H = BLAKE2b(secret), proof = BLAKE2b(H‖nonce)[:16], session key =
  BLAKE2b(H‖nonce‖"MVSH-K\\0")[:32], BLAKE2b keyed MAC on every keyed message),
  then CONSOLE one-shot or interactive line mode.
- Secrets never on argv: `--secret-file` (must be mode 0600) or `getpass`
  prompt. Refuses any non-loopback `--host`.
- `tests/test_mvsh_client.py` — the Phase 02 validation matrix.

### Kernel fix (regression found and repaired)

The remote console truncated captured output at RC_OUT_MAX (1 200 bytes) but
the status byte stayed RC_ST_OK: `console_capture_done` compared a length that
can never exceed the cap, so the TRUNC branch was dead. Added `rc_overflow`
(set by `vga_putchar` when a byte is dropped, reset in `console_take`, read in
`console_capture_done`) so a truncated answer honestly reports RC_ST_TRUNC.

### Security facts (determined, not assumed)

- The protocol **authenticates** (challenge-response over a stored hash) and
  **integrity-protects** (keyed BLAKE2b MAC on every post-handshake message),
  but it does **not encrypt**: the payload is plaintext on the wire. This client
  is loopback-only because of that.
- A wrong secret fails the AUTH frame's MAC, so the server drops the connection
  (documented "MAC mismatch drops the connection"); it does not send DENY.
- Authority is the `/admin` share flag: a console session runs as SYSTEM, and a
  non-admin share is refused by name with status 4. The console shares the local
  shell's state (cwd), one command at a time — the documented §6.1 limits.

### Evidence (disposable guest, loopback hostfwd 14450→guest 4450)

`python3 tests/test_mvsh_client.py` → **7 passed, 0 failed**:
1. firewall blocks before a rule; 2. correct secret runs a command;
3. wrong secret refused (MAC drop); 4. non-admin share refused;
5. long output truncated with status; 6. server survives a malformed frame;
7. reconnect works.

`make lint`, `make check-boot` both pass after the kernel change.

### Gate result

**PASS.** Host native-protocol client works against the real wire format with
correct/incorrect credentials, non-admin refusal, truncation, malformed-frame
recovery, reconnect and firewall behavior all validated on loopback. The
protocol is explicitly loopback-only (no confidentiality); documented in
`docs/REMOTE_ACCESS.md`. No host OpenSSH bridge was built (optional; deferred).

## Phase 03 — SSH feasibility and port

Status: **complete — go/no-go delivered (conditional GO, blocked on entropy)**.

Full review: [docs/ssh-feasibility.md](docs/ssh-feasibility.md).

### Decision

- **Dropbear: NO-GO.** Active and MIT-licensed (2026.90), but needs pty,
  getpwnam/passwd/shadow/authorized_keys, syslog, chroot and a full libc —
  none of which this kernel has. A port would be an unmaintainable fork.
- **Native minimal sshd (exec-only, publickey-only, loopback, libsodium):
  CONDITIONAL GO.** libsodium (ISC, audited) provides the required modern
  primitives: X25519, Ed25519, ChaCha20-Poly1305, SHA-256/HMAC/HKDF. TweetNaCl
  was rejected (XSalsa20 not ChaCha20; no SHA-256).
- **Entropy: HARD BLOCKER.** `devfs /dev/random` is a xorshift seeded to the
  constant `0xDEADBEEF` (`kernel/vfs.inc:2049`); no CSPRNG exists. Host-key
  generation and server startup must stay blocked until a ChaCha20/BLAKE2b
  CSPRNG is seeded from the existing RTC+PIT+tick harvest plus a persisted seed.

### Blockers before Phase 04

1. CSPRNG seeded from real entropy + persisted seed (and devfs /dev/random
   reading it).
2. ed25519 host-key generation + persistence in the Sett (`SECRET` value).
3. Authorized-keys provisioning (publickey-only) + explicit command allowlist.

### Gate result

**PASS (as an evaluation).** The go/no-go review, measured facts and explicit
blockers are recorded. No listener was exposed; no crypto invented. Phase 04 is
not started while the entropy blocker stands.

## Phase 03b — kernel CSPRNG (unblocks Phase 04)

Status: **complete — entropy blocker removed**.

Implemented `kernel/rng.inc`: a BLAKE2b hash chain `key_{i+1} = BLAKE2b(key_i ||
counter_i)`, seeded at boot from RTC + PIT counter + uptime + the ASLR avalanche
(`rng_init`), re-mixed with fresh timing entropy before every block
(`rng_mix_time`), and folded against a persisted 32-byte Sett seed
(`rng_load_seed`, value `RngSeed` under `\Registry\Machine\System`, written back
and saved on every boot). Wired into:

- `kernel.asm` — `rng_init` after `vm_init`, `rng_load_seed` after
  `sett_boot_load`, `%include "kernel/rng.inc"`.
- `kernel/vfs.inc` — `/dev/random` and `/dev/urandom` now answer from
  `rng_bytes` (the old constant-seeded xorshift is removed).
- `kernel/share.inc` — `share_random` (nonces for the MVSH proof) now draws
  from `rng_mix_time` + `rng_bytes`.

`programs/rngtest.asm` reads 16 bytes from `/dev/random` and prints them as
hex; two consecutive boots returned `B6094C501E136F68C98016546B7ECBC2` and
`DAC228A2279F2A5183BF266B8721858F`, proving the chain is seeded per-boot and
does not restart from a constant.

### Bug found and fixed during bring-up

`rng_bytes` subtracted `ecx` from the remaining byte count *after* `rep movsb`,
but `rep movsb` consumes `ecx` (leaves it zero). The loop therefore never made
progress: the destination pointer advanced one block per iteration without ever
stopping, walked over the generator's own state and the adjacent code, and
faulted. Fixed by stashing the copy count in `edx` before `rep movsb` and
subtracting that. (`programs/rngtest.asm` also had a 32-bit `rol ebp,4`
nibble-extraction bug that printed every byte as `00`; rewritten to shift/mask
per nibble.)

### Gate result

**PASS.** `/dev/random` returns non-zero, per-boot-fresh bytes;
`make check-boot` passes all self-tests; `tests/test_mvsh_client.py` still
passes 7/7 (the share nonce path uses the new generator). The two remaining
Phase 04 blockers are ed25519 host-key generation/persistence and
authorized-keys provisioning.

## Phase 04 — native sshd exec

Status: **complete — transport, publickey auth and a guarded exec allowlist all
interoperate with the host OpenSSH client**. The `ssh start|stop|status` command
gates the listener (off by default).

### Crypto foundation (first gate)

Vendored **libsodium 1.0.20** core (ISC, `c/crypto/libsodium/LICENSE`) into the
kernel C module and proved it in ring 0 against published vectors:

- `c/crypto/libsodium/` — the vendored sources (Ed25519 ref10 + core, X25519
  ref10, ChaCha20-Poly1305, SHA-256/512, HMAC-SHA256, HKDF-SHA256, verify,
  utils) and the full public/private header tree. The generic dispatchers
  (`crypto_auth.c`, `crypto_kdf.c`) are not compiled because they route to
  hmacsha512256/blake2b, which this tree does not vendor.
- `c/kmod/kmod.c` — the module now carries libsodium's `randombytes_*` hooks
  (answered by the kernel BLAKE2b CSPRNG through a new `host->randombytes`
  cdecl boundary), `sodium_init`/`sodium_misuse` shims, and allocator/errno
  stubs that resolve `utils.o` without giving the kernel a heap.
- `c/kmod/crypto_selftest.c` — known-answer tests: Ed25519 (RFC 8032 §7.1),
  X25519 (RFC 7748 §6.1), ChaCha20-Poly1305 (RFC 8439 §2.8.2), SHA-256
  (FIPS 180-4), HMAC-SHA256 (RFC 4231 #1), HKDF-SHA256 (RFC 5869 #1).
- `c/include/mv/cmod.h` + `kernel/cmod.inc` — host ABI v2 adds
  `randombytes(void *buf, u32 len)`, wired to `rng_bytes`.
- The C-module slot is enlarged 32 KB → 128 KB (`kernel/data.inc`, Makefile,
  `tools/check_cmodule.py`, `docs/TECHNICAL_REFERENCE.md`).

A key finding shaped this: **monocypher 4.x was rejected** after inspection —
its `crypto_eddsa_*` hashes with BLAKE2b, not SHA-512, so its signatures are
*not* RFC 8032 `ssh-ed25519` and would not interoperate with OpenSSH. That
confirms the feasibility review's libsodium choice.

`cmod` now prints `CRYPTO_OK` and `CMOD_OK` in the guest.

### Gate result (crypto foundation)

**PASS.** All six published vectors pass inside the running kernel, `make lint`,
`make check-boot` and `make check-cmodule` pass, and the share protocol still
passes.

### Host-key seed generation and persistence

Added `kernel/sshhost.inc`: `ssh_hostkey_ensure` runs after
`sett_boot_load` + `rng_load_seed` and loads the 32-byte Ed25519 seed from the
Sett (`\Registry\Machine\System` `SshHostKeySeed`, BINARY), or draws one from
the CSPRNG and persists it on first boot. Rotation = delete the value and
reboot. The seed is stable across boots (verified: two boots both show
`DC11FE84…`), and the public key will be derived from it by libsodium at
server start.

### Gate result (host key)

**PASS.** Seed generation + Sett persistence verified across two boots.

### Crypto dispatch ABI (NASM ↔ C module)

The kernel-side sshd is NASM (like the share server), so it needs to drive the
libsodium in the C module. `c/include/mv/cmod.h` now publishes eight cdecl
entry points in the module header (X25519 base/mult, SHA-256, HKDF-SHA256,
Ed25519 keypair/sign/verify, ChaCha20-Poly1305 encrypt/decrypt), implemented in
`c/kmod/crypto.c` and dispatched by `kernel/cmod.inc` wrappers that translate
the kernel's register convention into cdecl. `kernel/cmodcheck.inc` runs every
wrapper against the same published vectors through the boundary; the `cmod`
command now prints `CRYPTO_OK`, `CMOD_OK` and **`CDISP_OK`**.

### Gate result (dispatch)

**PASS.** All five dispatch groups pass through the cdecl boundary in the
running kernel. Remaining Phase 04 work: the SSH-2 binary packet transport,
authorized-keys provisioning with an explicit command allowlist, and the
loopback listener service.

### SSH-2 transport, auth and exec (`kernel/sshd.inc`)

Implemented the SSH-2 wire protocol as a single-pass, polled server (like the
share server): one listener on tcp/22, a small session table, and a state
machine VERSION → KEXINIT → ECDH → NEWKEYS → SERVICE → AUTH → EXEC.

- KEX: `curve25519-sha256` (RFC 8731), host key `ssh-ed25519` (RFC 8709, from
  the persisted Sett seed), cipher `chacha20-poly1305@openssh.com`.
- Plaintext and encrypted packet send/read, with the RFC 4253 exchange hash
  (the KEXINIT payloads are hashed under a "fake header" of length+1, type 20).
- Key derivation is the exact OpenSSH `derive_key` expansion: 64 bytes per
  direction, `K1 = SHA256(mpint(K) || H || letter || H)`, `K2 = SHA256(mpint(K)
  || H || K1)`.
- `chacha20-poly1305@openssh.com` is implemented with the raw libsodium
  ChaCha20 (8-byte nonce, 64-bit counter) + Poly1305 — **not** the IETF AEAD:
  the length field is encrypted with a *separate* header key (the second 32
  bytes of key material), the body with the main key at counter 1, and the tag
  covers encrypted length || encrypted body. Two new cmod dispatches
  (`cmod_chacha20_xor_ic`, `cmod_poly1305`) expose the primitives.
- The packet_length field carries the body length **without** the 16-byte tag,
  and sequence numbers count every packet without a NEWKEYS reset (that only
  happens with the strict-KEX extension, which the server does not offer).
- Publickey auth verifies `ssh-ed25519` signatures over the RFC 4252 signed
  data and answers the `has_signature=false` probe with `SSH_MSG_USERAUTH_PK_OK`.
- Exec opens one "session" channel and serves a small, documented allowlist:
  `uname`, `ver`, `help`, `echo <text>`; anything else returns
  "command not permitted" with exit 127. Output goes to stdout
  (`SSH_MSG_CHANNEL_DATA`) for an allowed command and to stderr
  (`SSH_MSG_CHANNEL_EXTENDED_DATA`, type 1) for the denial, so the client's
  stdout/stderr and the exit status stay truthful.
- Replay and tampering are rejected by construction: the Poly1305 tag is keyed
  by the per-packet sequence number, so a replayed or altered packet fails the
  MAC and the session is dropped.
- The listener is a polled kernel listener driven from the shell idle loop,
  exactly like the share server (`kernel/share.inc`) — not an SCM task. The
  firewall stays default-deny: opening the port is a separate
  `net fw add tcp 22`.
- `ssh start|stop|status` gates the listener; `ssh start` refuses when the
  crypto module is absent. Sessions, packet sizes and handshake steps are all
  bounded (`SSH_MAX_SESS`, `SSH_RX_BUF`, `SSH_MAX_PACKET`, `SSH_DEADLINE`).

### Authorized-key provisioning (Sett)

Authorized keys are 32-byte Ed25519 public keys stored concatenated in the Sett
value `\Registry\Machine\System\Ssh\AuthorizedKeys` (BINARY), loaded at boot by
`ssh_authkeys_load`. Default deny: with no value present there are no authorized
keys and logins are refused until one is provisioned. The console command

- `ssh key add <64 hex>` — append a public key (persisted, survives reboot),
- `ssh key list` — show the count and each key as 64 hex digits,
- `ssh key clear` — revoke every key and reload (back to default deny).

Verified end to end: with no keys `ssh` is refused ("Permission denied
(publickey)"); after `ssh key add` the test identity authenticates; after
`ssh key clear` it is refused again; the added key survives a reboot.

### Gate result (transport/auth/exec)

**PASS** against the host OpenSSH client (10.5p1):
`ssh test@127.0.0.1 uname` → `Mellivora OS v15.0.0 (x86)`; `echo hello world`,
`ver`, `help` all return their output; `cat /etc/passwd` is refused with exit
127. KEX completes with `curve25519-sha256` + `ssh-ed25519` +
`chacha20-poly1305@openssh.com` and the host signature verifies.

### Concurrency and slot-reclaim fixes + validation matrix

`tests/test_sshd.py` boots a disposable guest, provisions a key, and drives the
host OpenSSH client through a 9-case matrix (default deny, auth, echo, denied
command, wrong key, wrong pinned host key, two concurrent sessions, reconnect).
It exposed two defects, both now fixed in `kernel/sshd.inc`:

1. **Cross-contaminated handshakes.** The client version line, client KEXINIT
   and our KEXINIT were globals written in one session step and consumed in a
   later step, so two concurrent handshakes corrupted each other's exchange-hash
   inputs ("incorrect signature"). All three now live in the session record
   (`SSH_S_CVER`, `SSH_S_CKEX`, `SSH_S_SKEX` plus their length fields); the
   session record grew to 4972 + RX-buf bytes.
2. **Slot exhaustion.** A peer that aborted mid-handshake (refused key, wrong
   host key) left its session parked until the 6-second handshake deadline, so
   four rapid connections filled all `SSH_MAX_SESS` slots and the next client
   was closed with "connection closed". `ssh_session_step` now frees any
   non-EXEC session as soon as its socket is no longer `TCP_ESTABLISHED`.

Result: `python3 tests/test_sshd.py` → 9/9 PASS; `make lint`, `check-boot`,
`check-cmodule` PASS; `tests/test_loader.sh` and `tests/test_mvsh_client.py`
(7/7) PASS.

## Phase 05 — interactive session and hardening

### Decision: interactive shell deferred; PTY refused, not faked

Mellivora has no PTY/session abstraction. The only remote command path is the
share protocol's remote console, and `kernel/remote.inc` documents exactly why
it is not a session: it runs in the console's own context (moves the local
shell's cwd, executes as SYSTEM), has no pty, no echo, and no window size. A
full interactive SSH shell therefore cannot be provided honestly without
inventing that abstraction, so it is **deferred**, and the server does not fake
PTY semantics.

What Phase 05 delivers instead is clean, standards-conforming refusal plus the
hardening evidence:

- `ssh_do_exec` now refuses every channel request except `exec` with
  `SSH_MSG_CHANNEL_FAILURE` when the client asked for a reply: `pty-req`,
  `shell`, `env`, `signal`, `window-change`, `break`. An interactive
  `ssh user@host` now fails immediately with "shell request failed on channel
  0" instead of hanging; `ssh user@host command` is unchanged.
- Exec isolation: commands run through the fixed `ssh_exec_build_out` allowlist
  (`uname`, `ver`, `help`, `echo <text>`); they never enter the local shell,
  never touch its cwd or identity, and expose nothing SYSTEM-wide. That is
  strictly more isolated than the share remote console.
- Default-deny and capability checks: the listener is off until `ssh start`
  (which refuses without the crypto module); the firewall is default-deny and
  `net fw add tcp 22` must be issued explicitly; authentication is
  publickey-only against the Sett-backed authorized-key list.

### Hardening evidence (`tests/test_sshd.py`, now 10 cases)

- default deny, provisioned-key auth, echo, allowlist denial (exit 127),
  shell/PTY clean refusal, wrong key, wrong pinned host key, two concurrent
  sessions, malformed handshake (over-long version line) then reconnect.
- The matrix exposed and fixed both defects recorded under Phase 04:
  cross-contaminated KEX state (per-session V_C/I_C/I_S) and session-slot
  exhaustion on peer disconnect (free non-EXEC sessions as soon as the socket
  leaves `TCP_ESTABLISHED`).
- Key rotation/revocation: `ssh key clear` immediately revokes; `ssh key add`
  provisions; both persist via the Sett. The test now clears its key on exit
  so the reusable image never accumulates a full key list.
- Local console independence: SSH exec does not touch the console context; the
  mvsh client matrix (7/7) and loader matrix still pass.

### Gate result

**PASS for the deferral path.** `python3 tests/test_sshd.py` → 10/10 PASS,
`make lint` and `check-cmodule` PASS, `tests/test_mvsh_client.py` 7/7 PASS.
Full interactive session/PTY remains deferred pending a real PTY/session
abstraction; no PTY semantics are faked.

## Phase 06 — release qualification

### Qualification matrix

Reviewed against the tree's own conventions and the security model. Everything
below is loopback-only; no listener is on by default, and nothing was merged,
pushed or published.

| Area | Verdict | Evidence |
|---|---|---|
| Serial console (COM1) | PASS | `make check-boot` drives the shell over COM1; boot markers + all selftests reach the serial log |
| Native host client (MVSH) | PASS | `tests/test_mvsh_client.py` 7/7 (secret auth, run, refuse, truncate, malformed frame, reconnect) |
| SSH-2 handshake / KEX | PASS | `tests/test_sshd.py`: curve25519-sha256 + ssh-ed25519 + chacha20-poly1305@openssh.com against host OpenSSH 10.5p1 |
| Host verification | PASS | wrong pinned host key is refused (strict host checking case) |
| Public-key auth | PASS | default-deny, provisioned key accepted, different key refused |
| Authorization | PASS | allowlist only; `cat /etc/passwd` → exit 127 "command not permitted" |
| Exec | PASS | `uname`, `ver`, `help`, `echo`; long echo capped at 256 bytes, 2000-char command → 127 |
| Interactive isolation | NOT APPLICABLE | no PTY/session abstraction; shell/pty-req refused cleanly, not faked |
| Limits / parser | PASS | bounded rx/string parsing, over-long version line, malformed string lengths refused (see below) |
| Firewall | PASS | default-deny; `net fw add tcp 22` required; loopback rules unchanged |
| Key persistence / revocation | PASS | Sett-backed; add/list/clear persist and survive reboot |
| Clean shutdown | PASS | `ssh stop` closes listener + all sessions; `ssh status` reports |
| Existing regressions | PASS | `make lint`, `check-boot`, `check-cmodule`, `check-runtime` ("all runtime cases"), `check-twovm` (56 steps), `tests/test_loader.sh`, `tests/test_mvsh_client.py` |

### Security review finding (fixed before gate)

A connected client controls every length field in its `USERAUTH_REQUEST`, so a
string length larger than the bytes actually present let `ssh_auth_str` walk
past the packet payload and the signed-data builder then copy that over-long
"string" into `ssh_hash_buf`, overflowing it in kernel BSS. Fixed in
`9994137`:

- `ssh_auth_str` refuses any string that does not lie entirely inside
  `ssh_tx_buf + ssh_payload_len`.
- `ssh_do_auth` rejects malformed `pk_blob` (<51) and `sig_blob` (<83).
- `ssh_exec_build_out` caps the echo copy at `SSH_EXEC_OUT_MAX-1`.

### Resource impact

- kernel.bin: 3 102 768 bytes (limit 4 194 304) — SSH server, per-session
  KEX/crypto state and the Sett key list included.
- C module: 126 480 of 131 072 bytes in its 128 KB slot (unchanged by the
  SSH work; the two new dispatches reuse libsodium objects already linked).
- Session table: `SSH_MAX_SESS=4` × 7 020-byte record = 28 080 bytes BSS.

### Reproducible tests

```
make lint
make check-boot
make check-cmodule
make check-runtime          # QEMU runtime matrix; ~30-40 min with a busy host
make check-twovm            # two guests on a virtual Ethernet segment (56 steps)
python3 tests/test_sshd.py  # 10/10, loopback, disposable image
python3 tests/test_mvsh_client.py
./tests/test_loader.sh
```

Secure local startup, client setup, supported features, limitations, rollback
and key rotation are documented in `docs/REMOTE_ACCESS.md` §4.

### Gate result

**PASS.** All qualification checks green on the isolated branch
`dev/remote-access-ssh`.

### Publication (maintainer-approved)

On maintainer instruction the work was pushed and released at the repository's
current location (`James-HoneyBadger/Mellivora_OS`; the older `MellivoraOS`
name redirects):

- Merged to `main` via PR #2 (SSH work) and PR #3 (version bump).
- Full release: tag `v15.1.0`, "Mellivora OS v15.1.0 — native SSH-2 remote
  access", from `main`, marked Latest.
- OS version bumped to v15.1.0 across the kernel, POSIX `uname`, `neofetch`,
  app manifests/catalog, Containerfile, docs and CHANGELOG; a fresh boot
  reports `Mellivora OS v15.1.0 (x86)` over SSH.
- The earlier `remote-access-ssh-rc1` pre-release was superseded and removed.



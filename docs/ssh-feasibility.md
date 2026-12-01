# Mellivora native SSH-2 — feasibility and go/no-go review

Phase 03 deliverable. This is a design review; no listener is exposed and no
crypto is invented. Everything below is grounded in this tree's actual source
and authoritative upstream facts as of 2026-11.

## 1. Candidate server: Dropbear

- **Maintenance:** active. Latest release 2026.90 (May 2026); 2025.89 (Dec 2025)
  also current. Maintained by Matt Johnston (`mkj/dropbear`).
- **License:** MIT-style (compatible, but third-party attribution required).
- **Dependencies:** bundles libtommath + libtomcrypt; otherwise a full POSIX
  process model.
- **What it needs that Mellivora does not have (verified against this tree):**
  | Dropbear requirement | Mellivora state |
  |---|---|
  | `getpwnam`/`/etc/passwd`, shadow, `authorized_keys` | Accounts live in the Sett/credential store, not a POSIX passwd DB |
  | `openpty`/`forkpty` (PTY master/slave) | termios syscalls exist, but there is **no PTY abstraction** |
  | `select`/`poll` over mixed fds, signals, `waitpid` | `SYS_SELECT`/`SYS_POLL`/`SYS_FORK`/`SYS_WAITPID` exist, but the process model is the kernel's own, not POSIX |
  | `/dev/urandom` (CSPRNG) | `devfs` `/dev/random` exists but is a **constant-seeded xorshift** (`dev_rng_state` starts at `0xDEADBEEF`, `kernel/vfs.inc:2049`) — not cryptographically secure |
  | `syslog`, `chroot`, `setuid` to unprivileged user, full libc | absent; the C runtime is freestanding (`c/rt/`) |
- **Footprint:** a full Dropbear server binary is several hundred KB; the
  program window here is 768 KB (`PROGRAM_MAX_BYTES`), so it *fits* in principle,
  but the POSIX shim layer (pty, passwd, syslog, getpwnam, chroot) is the real
  cost, not the binary size.
- **Porting verdict:** a Dropbear port is a fork of a large POSIX codebase whose
  assumptions this kernel does not share. Not solo-maintainable here. **NO-GO.**

## 2. Crypto selection (for a native server, not Dropbear)

Modern OpenSSH interop requires, and a vetted library provides:

| SSH feature | Required primitive | Vetted source |
|---|---|---|
| Key exchange `curve25519-sha256` (RFC 8731) | X25519 + SHA-256/HKDF | libsodium `crypto_scalarmult_curve25519`, `crypto_hash_sha256`, `crypto_kdf_hkdf_sha256` |
| Host/user auth `ssh-ed25519` (RFC 8709) | Ed25519 (SHA-512 internally) | libsodium `crypto_sign_ed25519` |
| Encryption `chacha20-poly1305@openssh.com` | ChaCha20-Poly1305 (RFC 8439, SSH nonce variant) | libsodium `crypto_aead_chacha20poly1305_ietf` |
| Integrity (EtM, when negotiated) | HMAC-SHA256 | libsodium `crypto_auth_hmacsha256` |

**Choice: libsodium** (ISC license, independently audited, one dependency the
maintainer links rather than forks). TweetNaCl was rejected because it provides
XSalsa20-Poly1305 (not ChaCha20) and SHA-512 but not SHA-256, so it cannot drive
`chacha20-poly1305` or `curve25519-sha256` interop with current OpenSSH.

Only modern algorithms are specified: `curve25519-sha256`, `ssh-ed25519`,
`chacha20-poly1305@openssh.com`, HMAC-SHA256 for EtM. No RSA, no NIST P-256,
no AES-CBC, no SHA-1, no `ssh-rsa`, no password auth.

## 3. Entropy — the hard blocker

The directive requires proving an adequate entropy source before any key
generation or server startup.

- `kernel/vfs.inc:2049` seeds `dev_rng_state` to the constant `0xDEADBEEF`.
- `/dev/random` and `/dev/urandom` (devfs) read a plain xorshift over that state
  with **no fresh seed** — deterministic per boot.
- `share_random` XORs `tick_count` once per call (weak, guessable).
- `vm_init` (`kernel/vm.inc`) already harvests RTC + PIT + `tick_count` into
  `vm_rng`, but that generator is not the one `/dev/random` exposes.

**Verdict: NO adequate CSPRNG exists.** Until this is fixed, a native sshd MUST
NOT generate host keys or start (per the directive's own gate). The fix is
well-scoped: seed a ChaCha20 or BLAKE2b CSPRNG from the existing RTC+PIT+tick
harvest (and optionally keyboard/network packet timings), keep a persisted seed
file in the Sett, and make `devfs /dev/random` read it. This is a prerequisite,
not optional.

## 4. Design (what the go is for)

A narrowly-scoped, opt-in native SSH-2 **exec server**:

- **Listener:** default-off; loopback-only testing via QEMU hostfwd
  `127.0.0.1:2222 -> guest:22`; the service starts only when explicitly enabled.
- **Auth:** public-key only (`ssh-ed25519`), authorized keys provisioned in the
  Sett, never passwords, no `ssh-rsa`, no agent forwarding.
- **Identity → capability:** an authenticated key maps to an explicit
  least-privilege command allowlist. No SYSTEM shell, no shared local-console
  state; if real isolation is unavailable, the server is restricted to a
  documented harmless command allowlist and does not claim general admin.
- **Protocol surface:** OpenSSH non-interactive `ssh -T user@guest cmd`:
  one channel, exec request, stdout/stderr, truthful exit status.
- **Limits:** bounded packet/queue/timeouts, session cap, drop on malformed
  data; secrets never logged.
- **Persistence:** ed25519 host key generated once from the CSPRNG and stored in
  the Sett (`SECRET` value); `sett` permissions guard it. Key rotation = delete +
  regenerate, documented.
- **Audit:** every accepted/rejected auth and every command run writes a
  Chronicle record.

## 5. Go / no-go

| Component | Decision |
|---|---|
| Dropbear port | **NO-GO** (POSIX gap: pty, passwd, syslog, chroot; fork maintenance) |
| Native minimal sshd (exec-only, pubkey-only, libsodium) | **CONDITIONAL GO** |
| Entropy (CSPRNG) | **BLOCKER** — constant-seeded xorshift today; must be fixed first |
| Host-key persistence, authorized-keys, privilege model | **Design-ready** (Sett + account store exist) |

**Conclusion:** proceed to Phase 04 only after the CSPRNG blocker is resolved and
host-key/authorized-keys provisioning is implemented. Until then the working
serial (Phase 01) and native-protocol client (Phase 02) milestones are the
delivered, honest remote-access capabilities.

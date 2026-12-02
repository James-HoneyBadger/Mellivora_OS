# Vendored libsodium core

This directory carries the parts of [libsodium](https://doc.libsodium.org/)
1.0.20 that the native SSH-2 server needs, vendored rather than linked so the
kernel has no external build-time dependency and the exact audited sources are
part of the tree.

- **License:** ISC (see [LICENSE](LICENSE)).
- **Upstream:** <https://github.com/jedisct1/libsodium>, release 1.0.20.

## What is vendored

`src/` holds the unmodified upstream `.c` files (and the `.h` files those
sources include by relative path) for:

- `crypto_sign/ed25519` (ref10) and `crypto_core/ed25519` (ref10 field/group
  arithmetic) — Ed25519 for `ssh-ed25519` host keys and user auth;
- `crypto_scalarmult/curve25519` (ref10) — X25519 for `curve25519-sha256`;
- `crypto_aead/chacha20poly1305` + `crypto_stream/chacha20` + `crypto_onetimeauth/poly1305`
  — ChaCha20-Poly1305 (IETF) for the transport cipher;
- `crypto_hash/sha256`, `crypto_hash/sha512`, `crypto_auth/hmacsha256`,
  `crypto_kdf/hkdf` — SHA-256/512, HMAC-SHA256 and HKDF-SHA256;
- `crypto_verify`, `sodium/utils.c`, `sodium/version.c` — constant-time compare
  and the small utility surface the above depend on.

`include/sodium/` is the upstream public + private header tree, plus the
generated `version.h` (1.0.20). The config macros the upstream build would
produce are supplied on the compile command line instead (`-DCONFIGURED=1`).

## What is deliberately not vendored

- The generic dispatchers `crypto_auth.c` and `crypto_kdf.c` (they route to
  hmacsha512256 and BLAKE2b, which are not vendored; the server calls
  `crypto_auth_hmacsha256` and `crypto_kdf_hkdf_sha256` directly).
- `sodium/core.c` and `randombytes.c` — their platform glue is replaced by the
  small shims in `c/kmod/kmod.c` (the kernel CSPRNG answers `randombytes_buf`,
  and `sodium_init`/`sodium_misuse` are trivial in ring 0).
- All SIMD/architecture-specific paths (`sandy2x`, `dolbeau`, `sse2`, …): the
  kernel builds for a plain Pentium 4 with no SSE, so only the portable
  reference code is compiled.

Upstream is not modified; any divergence from upstream 1.0.20 is in
`c/kmod/kmod.c` and the Makefile rules that build this tree, not here.

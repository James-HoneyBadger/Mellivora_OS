/*
 * crypto.c - the cmod header's crypto entry points for the kernel-side sshd
 *
 * These are thin cdecl wrappers over the vendored libsodium so the NASM side
 * has one fixed, simple ABI per operation instead of libsodium's varied
 * signatures. Each returns 0 on success, -1 on failure. Buffers are caller
 * supplied (the kernel heap or the packet queue); nothing here allocates.
 *
 * Sizes are the SSH-relevant constants: 32-byte keys/public values, 64-byte
 * Ed25519 secret keys/signatures, 12-byte ChaCha20-Poly1305 IETF nonces.
 */
#include <mv/types.h>

#include "crypto_aead_chacha20poly1305.h"
#include "crypto_hash_sha256.h"
#include "crypto_kdf_hkdf_sha256.h"
#include "crypto_onetimeauth_poly1305.h"
#include "crypto_scalarmult_curve25519.h"
#include "crypto_sign_ed25519.h"
#include "crypto_stream_chacha20.h"

i32
cmod_x25519_base(u8 *pk32, const u8 *sk32)
{
    return crypto_scalarmult_curve25519_base(pk32, sk32);
}

i32
cmod_x25519(u8 *out32, const u8 *sk32, const u8 *peer32)
{
    return crypto_scalarmult_curve25519(out32, sk32, peer32);
}

i32
cmod_hash_sha256(u8 *out32, const u8 *in, u32 len)
{
    return crypto_hash_sha256(out32, in, (unsigned long long) len);
}

i32
cmod_hkdf_sha256(u8 *out, u32 outlen,
                 const u8 *ikm, u32 ikmlen,
                 const u8 *salt, u32 saltlen,
                 const u8 *info, u32 infolen)
{
    u8 prk[32];

    if (crypto_kdf_hkdf_sha256_extract(prk, salt, saltlen, ikm, ikmlen) != 0) {
        return -1;
    }
    crypto_kdf_hkdf_sha256_expand(out, outlen, (const char *) info, infolen,
                                  prk);
    return 0;
}

i32
cmod_ed25519_keypair(u8 *pk32, u8 *sk64, const u8 *seed32)
{
    return crypto_sign_ed25519_seed_keypair(pk32, sk64, seed32);
}

i32
cmod_ed25519_sign(u8 *sig64, u32 *siglen,
                  const u8 *msg, u32 msglen, const u8 *sk64)
{
    unsigned long long out = 0;

    if (crypto_sign_ed25519_detached(sig64, &out, msg,
            (unsigned long long) msglen, sk64) != 0) {
        return -1;
    }
    *siglen = (u32) out;
    return 0;
}

i32
cmod_ed25519_verify(const u8 *sig64, const u8 *msg, u32 msglen, const u8 *pk32)
{
    return crypto_sign_ed25519_verify_detached(sig64, msg,
               (unsigned long long) msglen, pk32);
}

i32
cmod_aead_encrypt(u8 *c, u32 *clen, const u8 *m, u32 mlen,
                  const u8 *ad, u32 adlen, const u8 *npub12, const u8 *k32)
{
    unsigned long long out = 0;

    if (crypto_aead_chacha20poly1305_ietf_encrypt(c, &out, m,
            (unsigned long long) mlen, ad, (unsigned long long) adlen,
            NULL, npub12, k32) != 0) {
        return -1;
    }
    *clen = (u32) out;
    return 0;
}

i32
cmod_aead_decrypt(u8 *m, u32 *mlen, const u8 *c, u32 clen,
                  const u8 *ad, u32 adlen, const u8 *npub12, const u8 *k32)
{
    unsigned long long out = 0;

    if (crypto_aead_chacha20poly1305_ietf_decrypt(m, &out, NULL, c,
            (unsigned long long) clen, ad, (unsigned long long) adlen,
            npub12, k32) != 0) {
        return -1;
    }
    *mlen = (u32) out;
    return 0;
}

i32
cmod_chacha20_xor_ic(u8 *c, const u8 *m, u32 mlen,
                     const u8 *nonce8, u32 ic, const u8 *k32)
{
    return crypto_stream_chacha20_xor_ic(c, m, (unsigned long long) mlen,
                                         nonce8, (uint64_t) ic, k32);
}

i32
cmod_poly1305(u8 *tag16, const u8 *in, u32 inlen, const u8 *k32)
{
    return crypto_onetimeauth_poly1305(tag16, in, (unsigned long long) inlen,
                                       k32);
}

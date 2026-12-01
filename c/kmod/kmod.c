/*
 * kmod.c - the C-built kernel module: crypto + runtime proof
 *
 * Phase 04 (native sshd) needs audited cryptography in ring 0. This module
 * carries the vendored libsodium core (see c/crypto/libsodium/LICENSE) and
 * proves, at boot and on `cmod`, that:
 *
 *   - the assembler, the linker script and this file agree on where the blob
 *     lands and what its header looks like (the original proof);
 *   - the freestanding runtime works (memcpy/memset/memcmp and friends);
 *   - the C-to-assembly boundary works in both directions (host->add and the
 *     new host->randombytes, which draws from the kernel BLAKE2b CSPRNG);
 *   - libsodium's Ed25519, X25519, ChaCha20-Poly1305, SHA-256/HMAC and HKDF
 *     match their published known-answer vectors.
 *
 * It prints nothing itself except through host->print (vga_print), so the
 * same code runs whether the console is text or serial.
 */
#include <mv/cmod.h>
#include <mv/objects.h>
#include <mv/string.h>
#include <mv/types.h>
#include <stdlib.h>

#include "randombytes.h"
#include "core.h"

static const cmod_host *host;

i32 crypto_selftest(void);              /* c/kmod/crypto_selftest.c */

/* c/kmod/crypto.c - the header's crypto entry points. */
i32 cmod_x25519_base(u8 *pk32, const u8 *sk32);
i32 cmod_x25519(u8 *out32, const u8 *sk32, const u8 *peer32);
i32 cmod_hash_sha256(u8 *out32, const u8 *in, u32 len);
i32 cmod_hkdf_sha256(u8 *out, u32 outlen, const u8 *ikm, u32 ikmlen,
                     const u8 *salt, u32 saltlen, const u8 *info, u32 infolen);
i32 cmod_ed25519_keypair(u8 *pk32, u8 *sk64, const u8 *seed32);
i32 cmod_ed25519_sign(u8 *sig64, u32 *siglen, const u8 *msg, u32 msglen,
                      const u8 *sk64);
i32 cmod_ed25519_verify(const u8 *sig64, const u8 *msg, u32 msglen,
                        const u8 *pk32);
i32 cmod_aead_encrypt(u8 *c, u32 *clen, const u8 *m, u32 mlen,
                      const u8 *ad, u32 adlen, const u8 *npub12, const u8 *k32);
i32 cmod_aead_decrypt(u8 *m, u32 *mlen, const u8 *c, u32 clen,
                      const u8 *ad, u32 adlen, const u8 *npub12, const u8 *k32);
i32 cmod_chacha20_xor_ic(u8 *c, const u8 *m, u32 mlen,
                         const u8 *nonce8, u32 ic, const u8 *k32);
i32 cmod_poly1305(u8 *tag16, const u8 *in, u32 inlen, const u8 *k32);

/* Reasons, in the order the checks run. The kernel prints the code, so a
 * failure names the check that failed instead of "something went wrong". */
enum {
    CMOD_ERR_NONE = 0,
    CMOD_ERR_HOST = 1,
    CMOD_ERR_STRLEN = 2,
    CMOD_ERR_MEMSET = 3,
    CMOD_ERR_MEMCPY = 4,
    CMOD_ERR_MEMMOVE = 5,
    CMOD_ERR_MEMCMP = 6,
    CMOD_ERR_STRCMP = 7,
    CMOD_ERR_HOST_CALL = 8,
    CMOD_ERR_RNG = 9,
    CMOD_ERR_CRYPTO = 10,
};

static const char *const reasons[] = {
    "ok",
    "host table rejected",
    "strlen",
    "memset",
    "memcpy",
    "memmove",
    "memcmp",
    "strcmp",
    "host->add",
    "randombytes",
    "crypto",
};

static const char banner[] =
    "CMOD: C module v1 in ring 0 (runtime ok, asm boundary ok)\r\n";
static const char crypto_banner[] =
    "CRYPTO_OK: ed25519 x25519 chacha20poly1305 sha256 hmac hkdf\r\n";

/* randombytes - libsodium's entropy hook, answered by the kernel CSPRNG.
 * These are the functions libsodium calls; every one funnels through
 * host->randombytes, which is rng_bytes in kernel/rng.inc. */
void
randombytes_buf(void *const buf, const size_t size)
{
    host->randombytes(buf, (u32) size);
}

uint32_t
randombytes_random(void)
{
    uint32_t v;

    host->randombytes(&v, sizeof v);
    return v;
}

uint32_t
randombytes_uniform(const uint32_t upper_bound)
{
    /* Rejection sampling: an unbiased value in [0, upper_bound). */
    uint32_t min;
    uint32_t r;

    if (upper_bound < 2) {
        return 0;
    }
    min = (uint32_t) (-upper_bound) % upper_bound;
    do {
        r = randombytes_random();
    } while (r < min);
    return r % upper_bound;
}

void
randombytes_stir(void)
{
}

int
randombytes_close(void)
{
    return 0;
}

/* sodium_init - libsodium's one-time setup. The CSPRNG is always ready by the
 * time this module runs, so there is nothing to initialise. */
int
sodium_init(void)
{
    return 0;
}

/* sodium_misuse - libsodium's invariant violation path. A misuse is a bug in
 * the caller, not recoverable state: say so and stop. */
void
sodium_misuse(void)
{
    host->print("CRYPTO: sodium_misuse\r\n");
    for (;;) {
        ;
    }
}

/* The libsodium allocator and errno hooks are referenced by utils.o's
 * sodium_malloc/allocarray/mlock family but never reached here: this module's
 * keys and buffers are kernel- or stack-allocated, not heap-allocated through
 * libsodium. They resolve to honest failures rather than an allocator the
 * kernel does not offer. */
int *
__errno_location(void)
{
    static int err;

    return &err;
}

void *
malloc(size_t size)
{
    (void) size;
    return 0;
}

void
free(void *ptr)
{
    (void) ptr;
}

/* abort - the kernel has no process to abandon; a call here is a bug in the
 * caller, so it stops like sodium_misuse does. */
void
abort(void)
{
    host->print("CRYPTO: abort\r\n");
    for (;;) {
        ;
    }
}

static i32 check_strlen(void)
{
    if (strlen("") != 0)
        return -1;
    if (strlen("Mellivora") != 9)
        return -1;
    if (strlen("a") != 1)
        return -1;
    return 0;
}

static i32 check_memset(void)
{
    u8 buf[37];
    u32 i;

    memset(buf, 0x5A, sizeof(buf));
    for (i = 0; i < sizeof(buf); i++) {
        if (buf[i] != 0x5A)
            return -1;
    }
    /* A partial fill must not touch the byte past it. */
    memset(buf, 0, 4);
    for (i = 0; i < 4; i++) {
        if (buf[i] != 0)
            return -1;
    }
    if (buf[4] != 0x5A)
        return -1;
    return 0;
}

static i32 check_memcpy(void)
{
    static const u8 src[16] = {
        0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
        0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
    };
    u8 dst[16];

    memset(dst, 0, sizeof(dst));
    memcpy(dst, src, sizeof(dst));
    if (memcmp(dst, src, sizeof(dst)) != 0)
        return -1;
    /* Copying nothing must change nothing. */
    memcpy(dst, src, 0);
    if (memcmp(dst, src, sizeof(dst)) != 0)
        return -1;
    return 0;
}

/* memmove is the one with a direction: the destination may start above the
 * source, where a forward copy would overwrite bytes it has not read yet. */
static i32 check_memmove(void)
{
    u8 buf[12];
    static const u8 pattern[12] = {
        'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l',
    };
    static const u8 right[12] = {
        'a', 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k',
    };
    static const u8 left[12] = {
        'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'k', 'l',
    };

    memcpy(buf, pattern, sizeof(buf));
    memmove(buf + 1, buf, 11);          /* overlapping, destination above */
    if (memcmp(buf, right, sizeof(buf)) != 0)
        return -1;

    memcpy(buf, pattern, sizeof(buf));
    memmove(buf, buf + 2, 10);          /* overlapping, destination below */
    if (memcmp(buf, left, sizeof(buf)) != 0)
        return -1;

    memcpy(buf, pattern, sizeof(buf));
    memmove(buf, buf, sizeof(buf));     /* no-op must not corrupt */
    if (memcmp(buf, pattern, sizeof(buf)) != 0)
        return -1;
    return 0;
}

static i32 check_memcmp(void)
{
    static const u8 a[4] = { 1, 2, 3, 4 };
    static const u8 b[4] = { 1, 2, 3, 4 };
    static const u8 c[4] = { 1, 2, 3, 5 };

    if (memcmp(a, b, sizeof(a)) != 0)
        return -1;
    if (memcmp(a, c, sizeof(a)) >= 0)
        return -1;
    if (memcmp(c, a, sizeof(a)) <= 0)
        return -1;
    if (memcmp(a, c, 3) != 0)           /* equal over the first three */
        return -1;
    return 0;
}

static i32 check_strcmp(void)
{
    if (strcmp("", "") != 0)
        return -1;
    if (strcmp("abc", "abc") != 0)
        return -1;
    if (strcmp("abc", "abd") >= 0)
        return -1;
    if (strcmp("abd", "abc") <= 0)
        return -1;
    if (strcmp("abc", "ab") <= 0)
        return -1;
    if (strncmp("abcdef", "abcxyz", 3) != 0)
        return -1;
    if (strncmp("abcdef", "abcxyz", 4) >= 0)
        return -1;
    return 0;
}

/* The C-to-assembly half. 20 + 22 = 42 is small enough to read off the
 * console and specific enough that a wrong argument order gives something
 * else. */
static i32 check_host_call(void)
{
    if (host->add(20, 22) != 42)
        return -1;
    if (host->add(0, 0) != 0)
        return -1;
    if (host->add(0xFFFFFFFEu, 1) != 0xFFFFFFFFu)
        return -1;
    return 0;
}

/* randombytes must not hand back an all-zero buffer: that is the same
 * failure a constant-seeded generator would have, and it would make every
 * libsodium key trivially guessable. The BLAKE2b chain makes this false with
 * overwhelming probability; the check is the cheap tripwire. */
static i32 check_rng(void)
{
    u8 buf[32];
    u32 i;
    u32 any = 0;

    host->randombytes(buf, sizeof(buf));
    for (i = 0; i < sizeof(buf); i++) {
        any |= buf[i];
    }
    if (any == 0)
        return -1;
    return 0;
}

static i32 cmod_init(const cmod_host *h)
{
    if (h == NULL)
        return -1;
    if (h->size != sizeof(cmod_host))
        return -1;
    if (h->api_version != CMOD_HOST_API_VERSION)
        return -1;
    if (h->add == NULL || h->print == NULL || h->randombytes == NULL)
        return -1;

    host = h;
    return 0;
}

static i32 cmod_selftest(void)
{
    i32 rc = CMOD_ERR_NONE;
    i32 crypto_rc = 0;

    if (host == NULL) {
        rc = CMOD_ERR_HOST;
    } else if (check_strlen() != 0) {
        rc = CMOD_ERR_STRLEN;
    } else if (check_memset() != 0) {
        rc = CMOD_ERR_MEMSET;
    } else if (check_memcpy() != 0) {
        rc = CMOD_ERR_MEMCPY;
    } else if (check_memmove() != 0) {
        rc = CMOD_ERR_MEMMOVE;
    } else if (check_memcmp() != 0) {
        rc = CMOD_ERR_MEMCMP;
    } else if (check_strcmp() != 0) {
        rc = CMOD_ERR_STRCMP;
    } else if (check_host_call() != 0) {
        rc = CMOD_ERR_HOST_CALL;
    } else if (check_rng() != 0) {
        rc = CMOD_ERR_RNG;
    } else if ((crypto_rc = crypto_selftest()) != 0) {
        rc = CMOD_ERR_CRYPTO;
    }

    if (rc == CMOD_ERR_NONE) {
        host->print(banner);
        host->print(crypto_banner);
    } else {
        host->print("CMOD: check failed: ");
        host->print(reasons[rc]);
        if (rc == CMOD_ERR_CRYPTO) {
            char code[2];

            code[0] = (char) ('0' + crypto_rc);
            code[1] = 0;
            host->print(" (");
            host->print(code);
            host->print(")");
        }
        host->print("\r\n");
    }
    return rc;
}

/* The linker script places this object's .cmod_head first, so the header is
 * at offset 0 of the blob where kernel/cmod.inc expects it. */
__attribute__((section(".cmod_head"), used))
const cmod_header cmod_export = {
    CMOD_MAGIC,
    CMOD_VERSION,
    (u32)sizeof(cmod_header),
    cmod_init,
    cmod_selftest,
    "kmod",
    cmod_x25519_base,
    cmod_x25519,
    cmod_hash_sha256,
    cmod_hkdf_sha256,
    cmod_ed25519_keypair,
    cmod_ed25519_sign,
    cmod_ed25519_verify,
    cmod_aead_encrypt,
    cmod_aead_decrypt,
    cmod_chacha20_xor_ic,
    cmod_poly1305,
};

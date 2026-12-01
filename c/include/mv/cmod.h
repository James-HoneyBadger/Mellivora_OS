/*
 * cmod.h - the contract between the kernel and a C-built kernel module
 *
 * A C subsystem is compiled and linked on its own and then assembled into the
 * kernel image at an address the assembler reports (kernel/cmod.inc and the
 * cmod slot in kernel/data.inc). Because it is linked on its own it has no
 * undefined symbols: everything it may call arrives in the host table passed
 * to init(). That keeps the boundary to one structure that both sides check,
 * rather than a linker symbol list that neither side can verify.
 *
 * Layout rules come from docs/spec/ABI.md section 3. Every offset and size
 * below is asserted, because kernel/cmod.inc reads these fields by number:
 * a field inserted in the middle must be a compile error, not a kernel that
 * calls something that is not there.
 */
#ifndef MV_CMOD_H
#define MV_CMOD_H

#include <mv/types.h>

#define CMOD_MAGIC   0x444F4D43u /* 'CMOD', little-endian */
#define CMOD_VERSION 1u

#define CMOD_HOST_API_VERSION 2u

/* What the kernel offers the module. `size` lets either side refuse a table
 * built against a different header instead of reading past it. */
typedef struct {
    u32 api_version;              /* offset 0  */
    u32 size;                     /* offset 4  sizeof(cmod_host) */
    u32 (*add)(u32, u32);         /* offset 8  NASM, cdecl */
    void (*print)(const char *);  /* offset 12 NASM, cdecl */
    void (*randombytes)(void *buf, u32 len); /* offset 16 NASM, cdecl */
} cmod_host;

/* What the module publishes, at the very start of its blob. */
typedef struct {
    u32 magic;                        /* offset 0  */
    u32 version;                      /* offset 4  */
    u32 size;                         /* offset 8  sizeof(cmod_header) */
    i32 (*init)(const cmod_host *);   /* offset 12 */
    i32 (*selftest)(void);            /* offset 16 */
    const char *name;                 /* offset 20 */
    /* Crypto entry points for the kernel-side sshd. All cdecl; each returns
     * 0 on success or -1 on failure (verify/decrypt: -1 = bad signature/tag). */
    i32 (*x25519_base)(u8 *pk32, const u8 *sk32);                /* 24 */
    i32 (*x25519)(u8 *out32, const u8 *sk32, const u8 *peer32);  /* 28 */
    i32 (*hash_sha256)(u8 *out32, const u8 *in, u32 len);        /* 32 */
    i32 (*hkdf_sha256)(u8 *out, u32 outlen,
                       const u8 *ikm, u32 ikmlen,
                       const u8 *salt, u32 saltlen,
                       const u8 *info, u32 infolen);             /* 36 */
    i32 (*ed25519_keypair)(u8 *pk32, u8 *sk64, const u8 *seed32);/* 40 */
    i32 (*ed25519_sign)(u8 *sig64, u32 *siglen,
                        const u8 *msg, u32 msglen, const u8 *sk64); /* 44 */
    i32 (*ed25519_verify)(const u8 *sig64, const u8 *msg, u32 msglen,
                          const u8 *pk32);                       /* 48 */
    i32 (*aead_encrypt)(u8 *c, u32 *clen, const u8 *m, u32 mlen,
                        const u8 *ad, u32 adlen,
                        const u8 *npub12, const u8 *k32);        /* 52 */
    i32 (*aead_decrypt)(u8 *m, u32 *mlen, const u8 *c, u32 clen,
                        const u8 *ad, u32 adlen,
                        const u8 *npub12, const u8 *k32);        /* 56 */
    i32 (*chacha20_xor_ic)(u8 *c, const u8 *m, u32 mlen,
                           const u8 *nonce8, u32 ic, const u8 *k32); /* 60 */
    i32 (*poly1305)(u8 *tag16, const u8 *in, u32 inlen,
                    const u8 *k32);                              /* 64 */
} cmod_header;

#define MV_OFFSETOF(type, field) ((u32)__builtin_offsetof(type, field))

/* The assembler sees these as plain numbers; cmod_load refuses the module at
 * boot when they disagree, so a mismatch fails closed and early. */
MV_STATIC_ASSERT(sizeof(u32) == 4, u32_size);
MV_STATIC_ASSERT(sizeof(void *) == 4, pointer_size);
MV_STATIC_ASSERT(sizeof(cmod_host) == 20, cmod_host_size);
MV_STATIC_ASSERT(sizeof(cmod_header) == 68, cmod_header_size);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_host, api_version) == 0, cmod_host_api);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_host, size) == 4, cmod_host_size_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_host, add) == 8, cmod_host_add_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_host, print) == 12, cmod_host_print_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_host, randombytes) == 16, cmod_host_rng_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_header, magic) == 0, cmod_magic_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_header, version) == 4, cmod_version_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_header, size) == 8, cmod_size_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_header, init) == 12, cmod_init_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_header, selftest) == 16, cmod_test_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_header, name) == 20, cmod_name_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_header, x25519_base) == 24, cmod_x25519_base_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_header, x25519) == 28, cmod_x25519_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_header, hash_sha256) == 32, cmod_hash_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_header, hkdf_sha256) == 36, cmod_hkdf_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_header, ed25519_keypair) == 40, cmod_keypair_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_header, ed25519_sign) == 44, cmod_sign_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_header, ed25519_verify) == 48, cmod_verify_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_header, aead_encrypt) == 52, cmod_aead_enc_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_header, aead_decrypt) == 56, cmod_aead_dec_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_header, chacha20_xor_ic) == 60, cmod_chacha20_off);
MV_STATIC_ASSERT(MV_OFFSETOF(cmod_header, poly1305) == 64, cmod_poly1305_off);

#endif /* MV_CMOD_H */

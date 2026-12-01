;=======================================================================
; cmodcheck.inc - prove the kernel can drive the module's crypto
;
; The C side self-tests libsodium; this side self-tests the cdecl boundary.
; Every wrapper in kernel/cmod.inc is called here with a published vector or a
; sign/encrypt round trip, so a wrong stack offset or argument order fails
; loudly instead of producing a subtly wrong handshake later.
;
; cmod_crypto_check returns 0 when every dispatch passes; the caller prints
; CDISP_OK / CDISP_FAIL <stage>.
;=======================================================================

; Scratch area for the checks.
cmodcheck_buf:   times 256 db 0
cmodcheck_len:   dd 0

;-----------------------------------------------------------------------
; cmod_dispatch_report - run cmod_crypto_check and print the verdict
;
; Called from the shell's `cmod` command after the module's own selftest, so
; both halves of the boundary are exercised on demand. Preserves registers.
;-----------------------------------------------------------------------
cmod_dispatch_report:
        pushad
        cmp byte [cmod_ready], 0
        je .cdr_absent
        call cmod_crypto_check
        test eax, eax
        jnz .cdr_fail
        mov esi, cch_disp_ok
        call vga_print
        jmp .cdr_done
.cdr_fail:
        mov [cch_disp_code], eax
        mov esi, cch_disp_fail
        call vga_print
        mov eax, [cch_disp_code]
        call vga_print_dec
        mov al, 10
        call vga_putchar
        jmp .cdr_done
.cdr_absent:
        mov esi, cch_disp_absent
        call vga_print
.cdr_done:
        popad
        ret

cch_disp_code:   dd 0
cch_disp_ok:     db "CDISP_OK", 10, 0
cch_disp_fail:   db "CDISP_FAIL ", 0
cch_disp_absent: db "CDISP_ABSENT", 10, 0

;-----------------------------------------------------------------------
; cmod_crypto_check - run every crypto dispatch once
;   Out: EAX = 0 ok, or the failing stage number
;-----------------------------------------------------------------------
cmod_crypto_check:
        pushad

        ; --- 1. SHA-256("abc") ---------------------------------------
        mov edi, cmodcheck_buf
        mov esi, cch_sha_msg
        mov ecx, 3
        call cmod_hash_sha256
        test eax, eax
        jnz .fail
        mov edi, cmodcheck_buf
        mov esi, cch_sha_want
        mov ecx, 32
        call cch_eq
        jnz .fail

        ; --- 2. X25519 (RFC 7748 6.1) --------------------------------
        mov edi, cmodcheck_buf           ; alice pk
        mov esi, cch_x_alice_sk
        call cmod_x25519_base
        test eax, eax
        jnz .fail2
        mov edi, cmodcheck_buf
        mov esi, cch_x_alice_pk
        mov ecx, 32
        call cch_eq
        jnz .fail2
        mov edi, cmodcheck_buf + 32      ; shared secret
        mov esi, cch_x_alice_sk
        mov edx, cch_x_bob_pk
        call cmod_x25519
        test eax, eax
        jnz .fail2
        mov edi, cmodcheck_buf + 32
        mov esi, cch_x_shared
        mov ecx, 32
        call cch_eq
        jnz .fail2

        ; --- 3. Ed25519 keypair/sign/verify ---------------------------
        mov edi, cmodcheck_buf           ; pk
        mov esi, cmodcheck_buf + 32      ; sk (64 bytes)
        mov edx, cch_ed_seed
        call cmod_ed25519_keypair
        test eax, eax
        jnz .fail3
        mov edi, cmodcheck_buf + 96      ; signature (64 bytes)
        mov esi, cmodcheck_len
        mov edx, cch_ed_msg              ; empty message pointer
        mov ecx, 0
        mov ebx, cmodcheck_buf + 32
        call cmod_ed25519_sign
        test eax, eax
        jnz .fail3
        mov edi, cmodcheck_buf + 96
        mov esi, cch_ed_msg
        mov ecx, 0
        mov edx, cmodcheck_buf
        call cmod_ed25519_verify
        test eax, eax
        jnz .fail3
        ; A tampered signature must be refused.
        xor byte [cmodcheck_buf + 96], 0x01
        mov edi, cmodcheck_buf + 96
        mov esi, cch_ed_msg
        mov ecx, 0
        mov edx, cmodcheck_buf
        call cmod_ed25519_verify
        cmp eax, 0
        je .fail3

        ; --- 4. ChaCha20-Poly1305 (RFC 8439 2.8.2) -------------------
        mov dword [cch_aead_blk + 0], cmodcheck_buf      ; c
        mov dword [cch_aead_blk + 4], cmodcheck_len      ; clen ptr
        mov dword [cch_aead_blk + 8], cch_aead_pt        ; m
        mov dword [cch_aead_blk + 12], 114               ; mlen
        mov dword [cch_aead_blk + 16], cch_aead_aad      ; ad
        mov dword [cch_aead_blk + 20], 12                ; adlen
        mov dword [cch_aead_blk + 24], cch_aead_nonce    ; npub
        mov dword [cch_aead_blk + 28], cch_aead_key      ; key
        mov edi, cch_aead_blk
        call cmod_aead_encrypt
        test eax, eax
        jnz .fail4
        mov edi, cmodcheck_buf
        mov esi, cch_aead_ct
        mov ecx, 130
        call cch_eq
        jnz .fail4
        mov dword [cch_aead_blk + 0], cmodcheck_buf + 130 ; m (decrypted)
        mov dword [cch_aead_blk + 4], cmodcheck_len       ; mlen ptr
        mov dword [cch_aead_blk + 8], cmodcheck_buf       ; c
        mov dword [cch_aead_blk + 12], 130                ; clen
        mov dword [cch_aead_blk + 16], cch_aead_aad       ; ad
        mov dword [cch_aead_blk + 20], 12                 ; adlen
        mov dword [cch_aead_blk + 24], cch_aead_nonce     ; npub
        mov dword [cch_aead_blk + 28], cch_aead_key       ; key
        mov edi, cch_aead_blk
        call cmod_aead_decrypt
        test eax, eax
        jnz .fail4
        mov edi, cmodcheck_buf + 130
        mov esi, cch_aead_pt
        mov ecx, 114
        call cch_eq
        jnz .fail4

        ; --- 5. HKDF-SHA256 (RFC 5869 test 1) ------------------------
        mov dword [cch_hkdf_blk + 0], cmodcheck_buf      ; out
        mov dword [cch_hkdf_blk + 4], 42                 ; outlen
        mov dword [cch_hkdf_blk + 8], cch_hkdf_ikm       ; ikm
        mov dword [cch_hkdf_blk + 12], 22                ; ikmlen
        mov dword [cch_hkdf_blk + 16], cch_hkdf_salt     ; salt
        mov dword [cch_hkdf_blk + 20], 13                ; saltlen
        mov dword [cch_hkdf_blk + 24], cch_hkdf_info     ; info
        mov dword [cch_hkdf_blk + 28], 10                ; infolen
        mov edi, cch_hkdf_blk
        call cmod_hkdf_sha256
        test eax, eax
        jnz .fail5
        mov edi, cmodcheck_buf
        mov esi, cch_hkdf_okm
        mov ecx, 42
        call cch_eq
        jnz .fail5

        ; --- 6. SSH chacha20-poly1305@openssh.com primitives ---------
        ; Zero a 32-byte input for keystream derivation.
        mov edi, cmodcheck_buf
        xor eax, eax
        mov ecx, 8
        cld
        rep stosd
        ; poly_key = ChaCha20 keystream (counter 0), 32 bytes.
        mov dword [cch_xor_blk + 0], cmodcheck_buf + 32   ; c
        mov dword [cch_xor_blk + 4], cmodcheck_buf + 0    ; m (zeros)
        mov dword [cch_xor_blk + 8], 32
        mov dword [cch_xor_blk + 12], cch_chacha_seq
        mov dword [cch_xor_blk + 16], 0
        mov dword [cch_xor_blk + 20], cch_chacha_key
        mov edi, cch_xor_blk
        call cmod_chacha20_xor_ic
        test eax, eax
        jnz .fail6
        mov edi, cmodcheck_buf + 32
        mov esi, cch_chacha_poly_want
        mov ecx, 32
        call cch_eq
        jnz .fail6
        ; header_enc = length (big-endian 68) XOR counter-0 keystream.
        mov dword [cch_xor_blk + 0], cmodcheck_buf + 64   ; c
        mov dword [cch_xor_blk + 4], cch_chacha_hdr_in    ; m
        mov dword [cch_xor_blk + 8], 4
        mov dword [cch_xor_blk + 12], cch_chacha_seq
        mov dword [cch_xor_blk + 16], 0
        mov dword [cch_xor_blk + 20], cch_chacha_key
        mov edi, cch_xor_blk
        call cmod_chacha20_xor_ic
        test eax, eax
        jnz .fail6
        mov edi, cmodcheck_buf + 64
        mov esi, cch_chacha_hdr_want
        mov ecx, 4
        call cch_eq
        jnz .fail6
        ; tag = Poly1305(header_enc, poly_key).
        mov edi, cmodcheck_buf + 68   ; tag out
        mov esi, cmodcheck_buf + 64   ; in = header_enc (4 bytes)
        mov ecx, 4
        mov edx, cmodcheck_buf + 32   ; key = poly_key
        call cmod_poly1305
        test eax, eax
        jnz .fail6
        mov edi, cmodcheck_buf + 68
        mov esi, cch_poly_want
        mov ecx, 16
        call cch_eq
        jnz .fail6

        xor eax, eax
        mov [esp + 28], eax
        popad
        ret

.fail:
        mov dword [esp + 28], 1
        popad
        ret
.fail2:
        mov dword [esp + 28], 2
        popad
        ret
.fail3:
        mov dword [esp + 28], 3
        popad
        ret
.fail4:
        mov dword [esp + 28], 4
        popad
        ret
.fail5:
        mov dword [esp + 28], 5
        popad
        ret
.fail6:
        mov dword [esp + 28], 6
        popad
        ret

;-----------------------------------------------------------------------
; cch_eq - constant bytes equal?  EDI=a, ESI=b, ECX=len → ZF set if equal
;-----------------------------------------------------------------------
cch_eq:
        push eax
        push ecx
        push edi
        push esi
.cch_loop:
        test ecx, ecx
        jz .cch_done
        mov al, [edi]
        cmp al, [esi]
        jne .cch_ne
        inc edi
        inc esi
        dec ecx
        jmp .cch_loop
.cch_ne:
        pop esi
        pop edi
        pop ecx
        pop eax
        or eax, 1                    ; clears ZF
        ret
.cch_done:
        pop esi
        pop edi
        pop ecx
        pop eax
        xor eax, eax
        test eax, eax                ; sets ZF
        ret

;-----------------------------------------------------------------------
; Vectors
;-----------------------------------------------------------------------
cch_sha_msg:  db "abc", 0
cch_sha_want: db 0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23
              db 0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad

cch_x_alice_sk: db 0x77,0x07,0x6d,0x0a,0x73,0x18,0xa5,0x7d,0x3c,0x16,0xc1,0x72,0x51,0xb2,0x66,0x45
                db 0xdf,0x4c,0x2f,0x87,0xeb,0xc0,0x99,0x2a,0xb1,0x77,0xfb,0xa5,0x1d,0xb9,0x2c,0x2a
cch_x_alice_pk: db 0x85,0x20,0xf0,0x09,0x89,0x30,0xa7,0x54,0x74,0x8b,0x7d,0xdc,0xb4,0x3e,0xf7,0x5a
                db 0x0d,0xbf,0x3a,0x0d,0x26,0x38,0x1a,0xf4,0xeb,0xa4,0xa9,0x8e,0xaa,0x9b,0x4e,0x6a
cch_x_bob_pk:   db 0xde,0x9e,0xdb,0x7d,0x7b,0x7d,0xc1,0xb4,0xd3,0x5b,0x61,0xc2,0xec,0xe4,0x35,0x37
                db 0x3f,0x83,0x43,0xc8,0x5b,0x78,0x67,0x4d,0xad,0xfc,0x7e,0x14,0x6f,0x88,0x2b,0x4f
cch_x_shared:   db 0x4a,0x5d,0x9d,0x5b,0xa4,0xce,0x2d,0xe1,0x72,0x8e,0x3b,0xf4,0x80,0x35,0x0f,0x25
                db 0xe0,0x7e,0x21,0xc9,0x47,0xd1,0x9e,0x33,0x76,0xf0,0x9b,0x3c,0x1e,0x16,0x17,0x42

cch_ed_seed: db 0x9d,0x61,0xb1,0x9d,0xef,0xfd,0x5a,0x60,0xba,0x84,0x4a,0xf4,0x92,0xec,0x2c,0xc4
             db 0x44,0x49,0xc5,0x69,0x7b,0x32,0x69,0x19,0x70,0x3b,0xac,0x03,0x1c,0xae,0x7f,0x60
cch_ed_msg:    db 0                          ; empty message

cch_aead_blk: times 8 dd 0
cch_aead_key:   db 0x80,0x81,0x82,0x83,0x84,0x85,0x86,0x87,0x88,0x89,0x8a,0x8b,0x8c,0x8d,0x8e,0x8f
                db 0x90,0x91,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0x9b,0x9c,0x9d,0x9e,0x9f
cch_aead_nonce: db 0x07,0x00,0x00,0x00,0x40,0x41,0x42,0x43,0x44,0x45,0x46,0x47
cch_aead_aad:   db 0x50,0x51,0x52,0x53,0xc0,0xc1,0xc2,0xc3,0xc4,0xc5,0xc6,0xc7
cch_aead_pt:    db 0x4c,0x61,0x64,0x69,0x65,0x73,0x20,0x61,0x6e,0x64,0x20,0x47,0x65,0x6e,0x74,0x6c
                db 0x65,0x6d,0x65,0x6e,0x20,0x6f,0x66,0x20,0x74,0x68,0x65,0x20,0x63,0x6c,0x61,0x73
                db 0x73,0x20,0x6f,0x66,0x20,0x27,0x39,0x39,0x3a,0x20,0x49,0x66,0x20,0x49,0x20,0x63
                db 0x6f,0x75,0x6c,0x64,0x20,0x6f,0x66,0x66,0x65,0x72,0x20,0x79,0x6f,0x75,0x20,0x6f
                db 0x6e,0x6c,0x79,0x20,0x6f,0x6e,0x65,0x20,0x74,0x69,0x70,0x20,0x66,0x6f,0x72,0x20
                db 0x74,0x68,0x65,0x20,0x66,0x75,0x74,0x75,0x72,0x65,0x2c,0x20,0x73,0x75,0x6e,0x73
                db 0x63,0x72,0x65,0x65,0x6e,0x20,0x77,0x6f,0x75,0x6c,0x64,0x20,0x62,0x65,0x20,0x69
                db 0x74,0x2e
cch_aead_ct:    db 0xd3,0x1a,0x8d,0x34,0x64,0x8e,0x60,0xdb,0x7b,0x86,0xaf,0xbc,0x53,0xef,0x7e,0xc2
                db 0xa4,0xad,0xed,0x51,0x29,0x6e,0x08,0xfe,0xa9,0xe2,0xb5,0xa7,0x36,0xee,0x62,0xd6
                db 0x3d,0xbe,0xa4,0x5e,0x8c,0xa9,0x67,0x12,0x82,0xfa,0xfb,0x69,0xda,0x92,0x72,0x8b
                db 0x1a,0x71,0xde,0x0a,0x9e,0x06,0x0b,0x29,0x05,0xd6,0xa5,0xb6,0x7e,0xcd,0x3b,0x36
                db 0x92,0xdd,0xbd,0x7f,0x2d,0x77,0x8b,0x8c,0x98,0x03,0xae,0xe3,0x28,0x09,0x1b,0x58
                db 0xfa,0xb3,0x24,0xe4,0xfa,0xd6,0x75,0x94,0x55,0x85,0x80,0x8b,0x48,0x31,0xd7,0xbc
                db 0x3f,0xf4,0xde,0xf0,0x8e,0x4b,0x7a,0x9d,0xe5,0x76,0xd2,0x65,0x86,0xce,0xc6,0x4b
                db 0x61,0x16,0x1a,0xe1,0x0b,0x59,0x4f,0x09,0xe2,0x6a,0x7e,0x90,0x2e,0xcb,0xd0,0x60
                db 0x06,0x91

cch_hkdf_blk:   times 8 dd 0
cch_hkdf_ikm:   db 0x0b,0x0b,0x0b,0x0b,0x0b,0x0b,0x0b,0x0b,0x0b,0x0b,0x0b,0x0b,0x0b,0x0b,0x0b,0x0b
                db 0x0b,0x0b,0x0b,0x0b,0x0b,0x0b
cch_hkdf_salt:  db 0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c
cch_hkdf_info:  db 0xf0,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,0xf9
cch_hkdf_okm:   db 0x3c,0xb2,0x5f,0x25,0xfa,0xac,0xd5,0x7a,0x90,0x43,0x4f,0x64,0xd0,0x36,0x2f,0x2a
                db 0x2d,0x2d,0x0a,0x90,0xcf,0x1a,0x5a,0x4c,0x5d,0xb0,0x2d,0x56,0xec,0xc4,0xc5,0xbf
                db 0x34,0x00,0x72,0x08,0xd5,0xb8,0x87,0x18,0x58,0x65

; OpenSSH chacha20-poly1305@openssh.com dispatch vector: key = 00..1f,
; seq = 0, length = 68. Values computed by an independent ChaCha20/Poly1305.
cch_xor_blk:        times 6 dd 0
cch_chacha_seq:     times 8 db 0
cch_chacha_key:     db 0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f
                    db 0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1a,0x1b,0x1c,0x1d,0x1e,0x1f
cch_chacha_hdr_in:  db 0x00,0x00,0x00,0x44
cch_chacha_poly_want: db 0x39,0xfd,0x2b,0x7d,0xd9,0xc5,0x19,0x6a,0x8d,0xbd,0x03,0x77,0xb8,0xdc,0x4a,0x49
                      db 0x8a,0x35,0xd8,0x6f,0xbc,0xde,0x6a,0xcc,0xb2,0xcc,0x7d,0x4c,0xd8,0xea,0x24,0x92
cch_chacha_hdr_want:  db 0x39,0xfd,0x2b,0x39
cch_poly_want:       db 0x03,0x95,0xad,0x1f,0xda,0x6f,0x13,0xe8,0x15,0x9c,0x85,0x9d,0x21,0xaf,0x6e,0xb3

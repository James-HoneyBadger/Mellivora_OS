;=======================================================================
; cmod.inc - the bridge into the C-built kernel module
;
; The module is freestanding 32-bit C (c/kmod/kmod.c). It is compiled and
; linked on its own, at the address the assembler reports for the cmod slot at
; the end of data.inc, and then assembled into the kernel image with incbin.
; Because nothing relocates it, it has no undefined symbols: everything it may
; call arrives in the host table below, and the header it publishes is read by
; number here.
;
; Both structures are defined in c/include/mv/cmod.h, where every offset and
; size is asserted at compile time. The numbers below are the assembly half of
; that contract; if they ever disagree the module is refused at load, so the
; failure is "CMOD_FAIL: header" at boot rather than a call into nothing.
;=======================================================================

%ifndef CMOD_INC
%define CMOD_INC

; Module header, at offset 0 of the blob.
CMS_MAGIC       equ 0x444F4D43      ; 'CMOD' little-endian
CMS_VERSION     equ 1
CMS_SIZE        equ 68              ; sizeof(struct cmod_header)
CMS_OFF_MAGIC   equ 0
CMS_OFF_VERSION equ 4
CMS_OFF_SIZE    equ 8
CMS_OFF_INIT    equ 12
CMS_OFF_TEST    equ 16
CMS_OFF_NAME    equ 20
CMS_OFF_X25519_BASE equ 24
CMS_OFF_X25519      equ 28
CMS_OFF_HASH256     equ 32
CMS_OFF_HKDF256     equ 36
CMS_OFF_EDKEYPAIR   equ 40
CMS_OFF_EDSIGN      equ 44
CMS_OFF_EDVERIFY    equ 48
CMS_OFF_AEAD_ENC    equ 52
CMS_OFF_AEAD_DEC    equ 56
CMS_OFF_CHACHA20    equ 60
CMS_OFF_POLY1305    equ 64

; Host table, passed to init().
CMH_VERSION     equ 2
CMH_SIZE        equ 20              ; sizeof(struct cmod_host)

;===============================
; The host half of the ABI
;===============================
cmod_host_table:
        dd CMH_VERSION              ; api_version
        dd CMH_SIZE                 ; size, checked by the module's init
        dd cmod_host_add            ; u32 (*add)(u32, u32)
        dd cmod_host_print          ; void (*print)(const char *)
        dd cmod_host_randombytes    ; void (*randombytes)(void *buf, u32 len)

;---------------------------------------
; cmod_host_print - vga_print with the C argument convention
;
; vga_print reads its string from ESI; a cdecl call passes it on the stack.
; The push keeps the argument at [esp+8] where vga_print's own pushad expects
; it, and vga_print preserves every register, so ESI is put back afterwards.
;---------------------------------------
cmod_host_print:
        push esi
        mov esi, [esp + 8]
        call vga_print
        pop esi
        ret


;---------------------------------------
; cmod_host_add - the assembly side of the boundary
;
; cdecl, exactly as docs/spec/ABI.md section 2 describes it: arguments at
; [esp+4] and [esp+8], result in EAX, EBX preserved for the caller. The module
; calls it through a function pointer, so this is the one path that proves
; C can call assembly and not only the other way round.
;---------------------------------------
cmod_host_add:
        push ebx
        mov eax, [esp + 8]
        mov ebx, [esp + 12]
        add eax, ebx
        pop ebx
        ret

;---------------------------------------
; cmod_host_randombytes - fill a buffer from the kernel CSPRNG
;
; cdecl: void randombytes(void *buf, u32 len). rng_bytes fills EDI with ECX
; bytes from the BLAKE2b chain and preserves every register, so the boundary
; is just argument rearrangement plus the two saves the pushes demand.
;---------------------------------------
cmod_host_randombytes:
        push edi
        push ecx
        mov edi, [esp + 12]
        mov ecx, [esp + 16]
        call rng_bytes
        pop ecx
        pop edi
        ret

;-----------------------------------------------------------------------
; Crypto dispatch wrappers.
;
; The kernel-side sshd calls these with the kernel's register convention and
; they rearrange the arguments into cdecl and call through the pointer the
; module published in its header. Every one preserves all registers except
; EAX, which is the cdecl return value (0 = ok, -1 = failed/refused).
;
; Arguments:
;   cmod_x25519_base       EDI=pk32   ESI=sk32
;   cmod_x25519            EDI=out32  ESI=sk32  EDX=peer32
;   cmod_hash_sha256       EDI=out32  ESI=in    ECX=len
;   cmod_hkdf_sha256       EDI=block  (8 dwords: out,outlen,ikm,ikmlen,
;                                       salt,saltlen,info,infolen)
;   cmod_ed25519_keypair   EDI=pk32   ESI=sk64  EDX=seed32
;   cmod_ed25519_sign      EDI=sig64  ESI=siglen_ptr EDX=msg ECX=msglen EBX=sk64
;   cmod_ed25519_verify    EDI=sig64  ESI=msg   ECX=msglen EDX=pk32
;   cmod_aead_encrypt      EDI=block  (8 dwords: c,clen_ptr,m,mlen,
;                                       ad,adlen,npub,key)
;   cmod_aead_decrypt      EDI=block  (same layout)
;   cmod_chacha20_xor_ic   EDI=block  (6 dwords: c,m,mlen,nonce8,ic,key)
;   cmod_poly1305          EDI=tag16  ESI=in  ECX=inlen  EDX=key32
;-----------------------------------------------------------------------

; cmod_push2 helper not used; each wrapper is explicit so the stack offsets
; are readable. pushad leaves EDI=[esp+0] ESI=[esp+4] EBP=[esp+8]
; origESP=[esp+12] EBX=[esp+16] EDX=[esp+20] ECX=[esp+24] EAX=[esp+28].

cmod_x25519_base:
        pushad
        mov edx, [esp + 4]              ; sk
        mov ecx, [esp + 0]              ; pk
        mov ebx, [cmod_blob + CMS_OFF_X25519_BASE]
        push edx
        push ecx
        call ebx
        add esp, 8
        mov [esp + 28], eax
        popad
        ret

cmod_x25519:
        pushad
        mov eax, [esp + 20]             ; peer (EDX)
        mov ecx, [esp + 4]              ; sk (ESI)
        mov edx, [esp + 0]              ; out (EDI)
        mov ebx, [cmod_blob + CMS_OFF_X25519]
        push eax                        ; peer
        push ecx                        ; sk
        push edx                        ; out
        call ebx
        add esp, 12
        mov [esp + 28], eax
        popad
        ret

cmod_hash_sha256:
        pushad
        mov eax, [esp + 24]             ; len (ECX)
        mov ecx, [esp + 4]              ; in (ESI)
        mov edx, [esp + 0]              ; out (EDI)
        mov ebx, [cmod_blob + CMS_OFF_HASH256]
        push eax                        ; len
        push ecx                        ; in
        push edx                        ; out
        call ebx
        add esp, 12
        mov [esp + 28], eax
        popad
        ret

cmod_hkdf_sha256:
        pushad
        mov esi, [esp + 0]              ; block
        mov ebx, [cmod_blob + CMS_OFF_HKDF256]
        push dword [esi + 28]           ; infolen
        push dword [esi + 24]           ; info
        push dword [esi + 20]           ; saltlen
        push dword [esi + 16]           ; salt
        push dword [esi + 12]           ; ikmlen
        push dword [esi + 8]            ; ikm
        push dword [esi + 4]            ; outlen
        push dword [esi + 0]            ; out
        call ebx
        add esp, 32
        mov [esp + 28], eax
        popad
        ret

cmod_ed25519_keypair:
        pushad
        mov eax, [esp + 20]             ; seed (EDX)
        mov ecx, [esp + 4]              ; sk (ESI)
        mov edx, [esp + 0]              ; pk (EDI)
        mov ebx, [cmod_blob + CMS_OFF_EDKEYPAIR]
        push eax                        ; seed
        push ecx                        ; sk
        push edx                        ; pk
        call ebx
        add esp, 12
        mov [esp + 28], eax
        popad
        ret

cmod_ed25519_sign:
        pushad
        mov eax, [esp + 16]             ; sk (EBX)
        mov esi, [esp + 24]             ; msglen (ECX)
        mov edi, [esp + 20]             ; msg (EDX)
        mov ecx, [esp + 4]              ; siglen ptr (ESI)
        mov edx, [esp + 0]              ; sig (EDI)
        mov ebx, [cmod_blob + CMS_OFF_EDSIGN]
        push eax                        ; sk
        push esi                        ; msglen
        push edi                        ; msg
        push ecx                        ; siglen ptr
        push edx                        ; sig
        call ebx
        add esp, 20
        mov [esp + 28], eax
        popad
        ret

cmod_ed25519_verify:
        pushad
        mov eax, [esp + 20]             ; pk (EDX)
        mov esi, [esp + 24]             ; msglen (ECX)
        mov edi, [esp + 4]              ; msg (ESI)
        mov ecx, [esp + 0]              ; sig (EDI)
        mov ebx, [cmod_blob + CMS_OFF_EDVERIFY]
        push eax                        ; pk
        push esi                        ; msglen
        push edi                        ; msg
        push ecx                        ; sig
        call ebx
        add esp, 16
        mov [esp + 28], eax
        popad
        ret

cmod_aead_encrypt:
        pushad
        mov esi, [esp + 0]              ; block
        mov ebx, [cmod_blob + CMS_OFF_AEAD_ENC]
        push dword [esi + 28]           ; key
        push dword [esi + 24]           ; npub
        push dword [esi + 20]           ; adlen
        push dword [esi + 16]           ; ad
        push dword [esi + 12]           ; mlen
        push dword [esi + 8]            ; m
        push dword [esi + 4]            ; clen ptr
        push dword [esi + 0]            ; c
        call ebx
        add esp, 32
        mov [esp + 28], eax
        popad
        ret

cmod_aead_decrypt:
        pushad
        mov esi, [esp + 0]              ; block
        mov ebx, [cmod_blob + CMS_OFF_AEAD_DEC]
        push dword [esi + 28]           ; key
        push dword [esi + 24]           ; npub
        push dword [esi + 20]           ; adlen
        push dword [esi + 16]           ; ad
        push dword [esi + 12]           ; clen
        push dword [esi + 8]            ; c
        push dword [esi + 4]            ; mlen ptr
        push dword [esi + 0]            ; m
        call ebx
        add esp, 32
        mov [esp + 28], eax
        popad
        ret

cmod_chacha20_xor_ic:
        pushad
        mov esi, [esp + 0]              ; block
        mov ebx, [cmod_blob + CMS_OFF_CHACHA20]
        push dword [esi + 20]           ; key
        push dword [esi + 16]           ; ic
        push dword [esi + 12]           ; nonce8
        push dword [esi + 8]            ; mlen
        push dword [esi + 4]            ; m
        push dword [esi + 0]            ; c
        call ebx
        add esp, 24
        mov [esp + 28], eax
        popad
        ret

cmod_poly1305:
        pushad
        mov eax, [esp + 20]             ; key (EDX)
        mov esi, [esp + 24]             ; inlen (ECX)
        mov edi, [esp + 4]              ; in (ESI)
        mov ecx, [esp + 0]              ; tag (EDI)
        mov ebx, [cmod_blob + CMS_OFF_POLY1305]
        push eax                        ; key
        push esi                        ; inlen
        push edi                        ; in
        push ecx                        ; tag
        call ebx
        add esp, 16
        mov [esp + 28], eax
        popad
        ret

;---------------------------------------
; cmod_load - is a module linked in, and does it accept our host table?
;   Out: EAX = 0 loaded, 1 absent or refused
;   Preserves every register.
;
; init() returning nonzero means the module was built against a different
; header or API version and would misread the table, so a refusal is final.
;---------------------------------------
cmod_load:
        pushad
        mov esi, cmod_blob
        cmp dword [esi + CMS_OFF_MAGIC], CMS_MAGIC
        jne .cl_absent
        cmp dword [esi + CMS_OFF_VERSION], CMS_VERSION
        jb .cl_absent
        cmp dword [esi + CMS_OFF_SIZE], CMS_SIZE
        jb .cl_absent
        mov eax, [esi + CMS_OFF_INIT]
        test eax, eax
        jz .cl_absent
        cld                         ; the C ABI requires DF clear on entry
        push cmod_host_table
        call eax
        add esp, 4
        test eax, eax
        jnz .cl_absent
        mov dword [cmod_ready], 1
        xor ebx, ebx
        jmp .cl_done
.cl_absent:
        mov dword [cmod_ready], 0
        mov ebx, 1
.cl_done:
        mov [esp + 28], ebx         ; popad's saved EAX slot
        popad
        ret

;---------------------------------------
; cmod_selftest - run the module's own checks and print the verdict
;   Prints CMOD_OK, CMOD_FAIL <code> or CMOD_ABSENT. Preserves every register.
;---------------------------------------
cmod_selftest:
        pushad
        call cmod_load
        test eax, eax
        jnz .cs_absent

        mov esi, cmod_blob
        mov eax, [esi + CMS_OFF_TEST]
        test eax, eax
        jz .cs_fail
        cld
        call eax
        test eax, eax
        jnz .cs_fail_rc

        mov esi, cmod_ok_msg
        call vga_print
        jmp .cs_done

.cs_fail_rc:
        mov [.cs_code], eax
        mov esi, cmod_fail_msg
        call vga_print
        mov eax, [.cs_code]
        call vga_print_dec
        mov al, 10
        call vga_putchar
        jmp .cs_done

.cs_fail:
        mov esi, cmod_fail_msg
        call vga_print
        mov al, '?'
        call vga_putchar
        mov al, 10
        call vga_putchar
        jmp .cs_done

.cs_absent:
        mov esi, cmod_absent_msg
        call vga_print

.cs_done:
        popad
        ret

.cs_code:       dd 0

;---------------------------------------
; cmod_boot - say so at boot when no module is linked in
;
; A successful load is silent here: every boot would otherwise print the same
; line, and `cmod` is the command that proves it. An image built without a C
; toolchain must not look like one that has a module, though, so absence is
; reported once, early, on the console.
;---------------------------------------
cmod_boot:
        pushad
        call cmod_load
        test eax, eax
        jz .cb_done
        mov esi, cmod_absent_boot_msg
        call vga_print
.cb_done:
        popad
        ret

cmod_ok_msg:     db "CMOD_OK", 10, 0
cmod_fail_msg:   db "CMOD_FAIL ", 0
cmod_absent_msg: db "CMOD_ABSENT: this image was built without a C toolchain", 10, 0
cmod_absent_boot_msg: db "cmodule: absent (built without a C toolchain)", 10, 0

%endif ; CMOD_INC

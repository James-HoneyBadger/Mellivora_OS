;=======================================================================
; sshhost.inc - the machine's SSH host identity
;
; Phase 04: a native sshd signs with a per-machine Ed25519 host key so a client
; can pin it across sessions. The 32-byte seed behind that key is generated
; once from the CSPRNG and persisted in the Sett under
; \Registry\Machine\System, exactly like the RNG seed next to it. The public
; key is derived from the seed at startup; the seed never leaves kernel memory
; once it has been read, and it is never printed.
;
; Only the seed is stored: libsodium derives the full keypair from it, so the
; hive holds the smallest secret that reproduces the identity.
;=======================================================================

ssh_hostkey_seed: times 32 db 0
ssh_hostkey_ready: db 0

ssh_seed_path: db "\Registry\Machine\System", 0
ssh_seed_name: db "SshHostKeySeed", 0

;-----------------------------------------------------------------------
; ssh_hostkey_ensure - load the persisted seed, or generate and persist one
;
; Called once after sett_boot_load and rng_load_seed. On a first boot the
; store is empty, so a fresh seed is drawn from rng_bytes and written back with
; sett_save; every later boot reads the same seed, so the host identity is
; stable. A seed that is present but the wrong size is treated as absent and
; replaced, which is also the rotation path (delete the value and reboot).
;-----------------------------------------------------------------------
ssh_hostkey_ensure:
        pushad
        mov edi, ssh_seed_path
        mov esi, ssh_seed_name
        call sett_kv_lookup
        jc .shk_generate

        call sett_val_base
        cmp dword [ebx + 4], SETT_T_BINARY
        jne .shk_generate
        mov esi, sett_arena
        add esi, [ebx + 8]
        mov ecx, [ebx + 12]
        cmp ecx, 32
        jb .shk_generate
        mov edi, ssh_hostkey_seed
        mov ecx, 32
        cld
        rep movsb
        mov byte [ssh_hostkey_ready], 1
        popad
        ret

.shk_generate:
        mov edi, ssh_hostkey_seed
        mov ecx, 32
        call rng_bytes
        mov edi, ssh_seed_path
        mov esi, ssh_seed_name
        mov edx, ssh_hostkey_seed
        mov ecx, 32
        call sett_kv_set_bin
        call sett_save
        mov byte [ssh_hostkey_ready], 1
        popad
        ret

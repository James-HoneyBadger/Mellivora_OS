;=======================================================================
; rng.inc - a cryptographic random number generator
;
; The generator /dev/random and /dev/urandom answer from here, and the share
; protocol draws its nonces from here too. It is a BLAKE2b hash chain over a
; 32-byte key and a counter:
;
;   key_{i+1} = BLAKE2b(key_i || counter_i)      (32 bytes)
;
; so an observer who learns one output block still cannot walk the chain
; backwards, and forward blocks need the key they do not have. The key is
; seeded at boot from the RTC, the PIT counter and the uptime, and it is
; re-mixed with fresh timing entropy before every block, which is the
; continuous reseed that keeps a cheap boot-time seed from staying the whole
; state. A persisted 32-byte seed from the Sett is folded in once the machine
; hive is loaded (rng_load_seed), and a fresh seed is stored back, so a reboot
; does not restart from the same boot-time sources.
;
; This is not a hardware entropy source. It is a deterministic, cryptographically
; strong stream seeded from the machine's available timing sources; that is the
; honest statement, and a caller that needs more must not claim it has it.
;=======================================================================

rng_key:     times 32 db 0          ; the current chain value
rng_ctr:     dd 0                   ; counter, incremented per block
rng_inbuf:   times 36 db 0          ; key || counter (32 + 4)
rng_outbuf:  times 32 db 0          ; one hash output
rng_dest:    dd 0
rng_left:    dd 0

;-----------------------------------------------------------------------
; rng_init - seed the chain from RTC + PIT + uptime
;
; Runs once at boot, before the scheduler exists, so it is single-threaded
; and may use BLAKE2b without the lock. The PIT counter behind port 0x40
; counts down at 1.19 MHz, so consecutive reads differ on every boot.
;-----------------------------------------------------------------------
rng_init:
        pushad
        call rtc_read_time
        mov edi, rng_inbuf
        mov al, [rtc_sec]
        stosb
        mov al, [rtc_min]
        stosb
        mov al, [rtc_hour]
        stosb
        mov al, [rtc_day]
        stosb
        mov al, [rtc_month]
        stosb
        mov al, [rtc_year]
        stosb
        mov ecx, 8                      ; 8 counter reads = 16 bytes of jitter
.ri_pit:
        in  al, 0x40
        stosb
        in  al, 0x40
        stosb
        loop .ri_pit
        mov eax, [tick_count]
        stosd
        mov eax, [vm_rng]               ; the avalanche the ASLR seeder made
        stosd

        ; key = BLAKE2b(harvest), and the counter starts from the harvest.
        mov eax, rng_key
        mov ecx, 32
        mov edx, rng_inbuf
        mov ebx, edi
        sub ebx, rng_inbuf              ; bytes actually harvested
        call b2b_hash
        mov eax, [rng_inbuf]
        mov [rng_ctr], eax
        popad
        ret

;-----------------------------------------------------------------------
; rng_mix_time - fold fresh timing entropy into the key
;-----------------------------------------------------------------------
rng_mix_time:
        push eax
        mov eax, [tick_count]
        xor [rng_key], eax
        in  al, 0x40
        xor byte [rng_key], al
        pop eax
        ret

;-----------------------------------------------------------------------
; rng_bytes - fill EDI with ECX bytes of the chain's output
;
; BLAKE2b has one shared state, so the hash runs under a2_lock the same way
; the share protocol's hash and MAC do.
;-----------------------------------------------------------------------
rng_bytes:
        pushad
        mov [rng_dest], edi
        mov [rng_left], ecx
.rb_loop:
        cmp dword [rng_left], 0
        je .rb_done
        call rng_mix_time

        mov edi, a2_lock
        call spin_lock
        mov esi, rng_key
        mov edi, rng_inbuf
        mov ecx, 32
        cld
        rep movsb
        mov eax, [rng_ctr]
        mov [rng_inbuf + 32], eax
        mov eax, rng_outbuf
        mov ecx, 32
        mov edx, rng_inbuf
        mov ebx, 36
        call b2b_hash
        mov edi, a2_lock
        call spin_unlock

        ; Advance the chain: the next key is this block.
        mov esi, rng_outbuf
        mov edi, rng_key
        mov ecx, 32
        cld
        rep movsb
        inc dword [rng_ctr]

        ; Copy what was asked for, at most one block. The byte count is
        ; stashed in EDX first: rep movsb consumes ECX, so subtracting it
        ; afterwards would subtract zero and the loop would never end.
        mov ecx, [rng_left]
        cmp ecx, 32
        jbe .rb_copy
        mov ecx, 32
.rb_copy:
        mov esi, rng_outbuf
        mov edi, [rng_dest]
        mov edx, ecx
        cld
        rep movsb
        mov [rng_dest], edi
        sub [rng_left], edx
        jmp .rb_loop
.rb_done:
        popad
        ret

;-----------------------------------------------------------------------
; rng_load_seed - fold the persisted seed in, and store a fresh one
;
; Called once the machine hive is loaded. The Sett holds the previous boot's
; seed as a 32-byte BINARY value under \Registry\Machine\System; it is folded
; into the key and replaced with a fresh block, and the hive is saved at once
; so a crash later cannot strand the machine on the same seed.
;-----------------------------------------------------------------------
rng_seed_path: db "\Registry\Machine\System", 0
rng_seed_name: db "RngSeed", 0

rng_load_seed:
        pushad
        mov edi, rng_seed_path
        mov esi, rng_seed_name
        call sett_kv_lookup
        jc .rls_new
        call sett_val_base
        cmp dword [ebx + 4], SETT_T_BINARY
        jne .rls_new
        mov esi, sett_arena
        add esi, [ebx + 8]
        mov ecx, [ebx + 12]
        cmp ecx, 32
        jb .rls_new
        mov edi, rng_key
.rls_fold:
        mov eax, [esi]
        xor [edi], eax
        add esi, 4
        add edi, 4
        sub ecx, 4
        jnz .rls_fold

.rls_new:
        ; Rotate past the boot-time seed and persist the new chain value.
        mov edi, rng_key
        mov ecx, 32
        call rng_bytes
        mov edi, rng_seed_path
        mov esi, rng_seed_name
        mov edx, rng_key
        mov ecx, 32
        call sett_kv_set_bin
        call sett_save
        popad
        ret


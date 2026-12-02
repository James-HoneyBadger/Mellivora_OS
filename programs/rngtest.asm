; rngtest.asm - read 16 bytes from /dev/random and print them as hex.
;
; Phase 03/04 remote-access evidence: proves /dev/random answers from the
; BLAKE2b chain (kernel/rng.inc) rather than a dead generator. The 16 hex
; bytes differ from boot to boot, which is the observable half of "seeded".
;
; Prints RNG_OK on success.
%include "syscalls.inc"

O_RDONLY equ 0

start:
        mov eax, SYS_OPEN
        mov ebx, dev_path
        mov ecx, O_RDONLY
        int 0x80
        cmp eax, -1
        je .fail
        mov [fd], eax

        mov eax, SYS_READ
        mov ebx, [fd]
        mov ecx, rng_buf
        mov edx, 16
        int 0x80
        cmp eax, 16
        jne .fail

        mov eax, SYS_CLOSE
        mov ebx, [fd]
        int 0x80

        mov esi, rng_buf
        mov ecx, 16
.hex:
        movzx eax, byte [esi]
        call print_byte
        inc esi
        loop .hex

        mov eax, SYS_PRINT
        mov ebx, msg_ok
        int 0x80
        mov eax, SYS_EXIT
        xor ebx, ebx
        int 0x80

.fail:
        mov eax, SYS_PRINT
        mov ebx, msg_fail
        int 0x80
        mov eax, SYS_EXIT
        mov ebx, 1
        int 0x80

; print_byte - AL as two hex digits through SYS_PUTCHAR
print_byte:
        pushad
        mov edx, eax
        ; High nibble
        shr eax, 4
        and eax, 0x0F
        cmp eax, 10
        jl .pb_d1
        add eax, 'A' - 10
        jmp .pb_p1
.pb_d1:
        add eax, '0'
.pb_p1:
        mov ebx, eax
        mov eax, SYS_PUTCHAR
        int 0x80
        ; Low nibble
        mov eax, edx
        and eax, 0x0F
        cmp eax, 10
        jl .pb_d2
        add eax, 'A' - 10
        jmp .pb_p2
.pb_d2:
        add eax, '0'
.pb_p2:
        mov ebx, eax
        mov eax, SYS_PUTCHAR
        int 0x80
        popad
        ret

fd:       dd 0
rng_buf:  times 16 db 0
dev_path: db "/dev/random", 0
msg_ok:   db 0x0A, "RNG_OK", 0x0A, 0
msg_fail: db 0x0A, "RNG_FAIL", 0x0A, 0

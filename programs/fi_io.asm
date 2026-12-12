; fi_io.asm - arm the FI_IO disk-write fault for the next 1 000 000 writes
;
; A test helper for the native installer's failure path: with every disk write
; failing, `install` must report INSTALL_FAIL and leave the target without a
; boot sector, never claim success. The budget is far larger than any install
; issues, so every write of the run fails.
;
; Run as:  fi_io
%include "syscalls.inc"

FI_OP_IO equ 2
FI_OP_IO_AT equ 6

start:
        ; With an argument, allow exactly one write before failing all
        ; subsequent writes (installer boot-sector invalidation regression).
        mov eax, SYS_GETARGS
        mov ebx, args
        int 0x80
        test eax, eax
        jle .all
        mov esi, args
.skip_space:
        cmp byte [esi], ' '
        jne .parse
        inc esi
        jmp .skip_space
.parse:
        cmp byte [esi], '1'
        jne .all
        cmp byte [esi + 1], 0
        jne .all
        mov eax, SYS_FAULTINJECT
        mov ebx, FI_OP_IO_AT
        mov ecx, 1
        mov edx, 1000000
        int 0x80
        jmp .exit
.all:
        mov eax, SYS_FAULTINJECT
        mov ebx, FI_OP_IO
        mov ecx, 1000000
        int 0x80
.exit:
        mov eax, SYS_EXIT
        xor ebx, ebx
        int 0x80

args: times 512 db 0

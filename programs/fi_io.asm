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

start:
        mov eax, SYS_FAULTINJECT
        mov ebx, FI_OP_IO
        mov ecx, 1000000
        int 0x80
        mov eax, SYS_EXIT
        xor ebx, ebx
        int 0x80

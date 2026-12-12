; fi_disk_sweep.asm - fail one chosen disk write inside a file create
;
; fault_inject_test arms a budget, and a budget can only ever fail the *first*
; writes: the journal marks the transaction failed on the first write it cannot
; log, so every later write is refused and the create stops at the front door.
; That leaves the interesting boundaries - the bitmap, the free count, the
; directory entry, the commit marker - untested.
;
; This fails one chosen write instead: the argument says how many writes pass
; before the fault, so the harness can walk the create write by write, one boot
; per position. The create must do exactly one of two things: report the error,
; or succeed and read back the bytes it was given. A success for a file that was
; rolled back is the failure this looks for, and it is exactly what a commit
; whose marker never reached the disk used to produce.
;
; Run as:  fi_disk_sweep <skip>     (9999 = arm nothing, the control)
; Output:  FI_SWEEP_AT <skip>=E     the create reported the failure
;          FI_SWEEP_AT <skip>=O     the create succeeded and read back
;          FI_SWEEP_FAIL <letter>   success without the payload, or an answer
;                                   that is neither 0 nor -1

%include "syscalls.inc"

FI_OP_CLEAR equ 0
FI_OP_IO_AT equ 6               ; EBX=6: ECX writes pass, then EDX fail
NO_FAULT    equ 9999

start:
        mov eax, SYS_CHDIR
        mov ebx, path_root
        int 0x80

        ; Parse the position: decimal digits, nothing else.
        mov eax, SYS_GETARGS
        mov ebx, argbuf
        int 0x80
        cmp eax, 0
        jle .fail_args
        mov esi, argbuf
.skip_space:
        mov al, [esi]
        cmp al, ' '
        jne .digits
        inc esi
        jmp .skip_space
.digits:
        xor edx, edx
.digit_loop:
        movzx eax, byte [esi]
        sub eax, '0'
        cmp eax, 9
        ja .parsed
        imul edx, edx, 10
        add edx, eax
        inc esi
        jmp .digit_loop
.parsed:
        mov [skip], edx

        cmp edx, NO_FAULT
        je .armed
        mov eax, SYS_FAULTINJECT
        mov ebx, FI_OP_IO_AT
        mov ecx, edx
        mov edx, 1
        int 0x80
.armed:
        mov eax, SYS_FWRITE
        mov ebx, name_tmp
        mov ecx, payload
        mov edx, payload_len
        xor esi, esi
        int 0x80

        push eax
        mov eax, SYS_FAULTINJECT
        xor ebx, ebx
        int 0x80
        pop eax

        cmp eax, -1
        je .reported
        cmp eax, 0
        jne .fail_write
        mov al, 'O'
        jmp .check_read

.check_read:
        ; It claims the file is there: it has to read back as written.
        push eax
        mov eax, SYS_FREAD
        mov ebx, name_tmp
        mov ecx, io_buf
        int 0x80
        cmp eax, payload_len
        jne .fail_read
        mov esi, io_buf
        mov edi, payload
        mov ecx, payload_len
        cld
        repe cmpsb
        jne .fail_read
        pop eax
        jmp .cleanup

.reported:
        mov al, 'E'

.cleanup:
        push eax                        ; keep the verdict letter
        mov eax, SYS_DELETE
        mov ebx, name_tmp
        int 0x80
        mov eax, SYS_PRINT
        mov ebx, msg_at
        int 0x80
        mov eax, [skip]
        call print_dec
        mov eax, SYS_PUTCHAR
        mov ebx, '='
        int 0x80
        pop eax
        movzx ebx, al
        mov eax, SYS_PUTCHAR
        int 0x80
        call newline
        xor ebx, ebx
        mov eax, SYS_EXIT
        int 0x80

.fail_write:
        mov al, 'W'
        jmp .fail
.fail_read:
        pop eax
        mov al, 'D'
        jmp .fail
.fail_args:
        mov al, 'A'
.fail:
        mov [stage], al
        mov byte [stage + 1], 0
        mov eax, SYS_PRINT
        mov ebx, msg_fail
        int 0x80
        mov eax, SYS_PRINT
        mov ebx, stage
        int 0x80
        call newline
        mov ebx, 1
        mov eax, SYS_EXIT
        int 0x80

newline:
        push eax
        push ebx
        mov eax, SYS_PUTCHAR
        mov ebx, 10
        int 0x80
        pop ebx
        pop eax
        ret

path_root:  db "/", 0
name_tmp:   db "fi_sweep.tmp", 0
payload:    db "FAULT-SWEEP-PAYLOAD-0123456789-ABCDEFGHIJ-abcdefghij-END", 0
payload_len equ $ - payload - 1

msg_at:     db "FI_SWEEP_AT ", 0
msg_fail:   db "FI_SWEEP_FAIL ", 0

skip:       dd 0
stage:      db '0', 0
argbuf:     times 32 db 0
io_buf:     times 128 db 0

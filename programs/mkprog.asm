; mkprog.asm - Generate a hello-world program template
; Developer tooling. Lowers the floor for new contributors.
;
; Usage: mkprog <name>        Creates ./<name>.asm (assembly skeleton)
;        mkprog -c <name>     Creates ./<name>.c (TCC C skeleton)
;
; The C skeleton is the loop the in-guest toolchain can run end to end:
; edit <name>.c, then `tcc <name>.c` compiles it to <name>.bin and runs it.
; The assembly skeleton is built with the host NASM toolchain; the in-guest
; `asm` command is an instruction encoder, not a program assembler.

%include "syscalls.inc"

start:
        mov eax, SYS_GETARGS
        mov ebx, argbuf
        mov ecx, 127
        int 0x80
        test eax, eax
        jle .usage

        ; Optional -c selects the C skeleton.
        mov esi, argbuf
        cmp byte [esi], '-'
        jne .trim
        cmp byte [esi + 1], 'c'
        jne .trim
        cmp byte [esi + 2], ' '
        jne .trim
        mov dword [c_mode], 1
        add esi, 3
.skip_spaces:
        cmp byte [esi], ' '
        jne .trim
        inc esi
        jmp .skip_spaces

.trim:
        ; Trim leading and trailing whitespace, then copy the name.
        mov edi, name_buf
        xor ecx, ecx
.copy_name:
        mov al, [esi]
        test al, al
        jz .name_done
        cmp al, ' '
        je .name_sep
        cmp al, 9
        je .name_sep
        cmp al, 10
        je .name_sep
        cmp ecx, 120
        jae .usage
        stosb
        inc ecx
        inc esi
        jmp .copy_name
.name_sep:
        mov byte [edi], 0
        jmp .name_ready
.name_done:
        mov byte [edi], 0
.name_ready:
        cmp byte [name_buf], 0
        je .usage

        ; Build "<name>.asm" or "<name>.c".
        mov esi, name_buf
        mov edi, path
.copy_path:
        mov al, [esi]
        test al, al
        jz .path_ext
        stosb
        inc esi
        jmp .copy_path
.path_ext:
        cmp dword [c_mode], 0
        jne .path_c
        mov byte [edi], '.'
        mov byte [edi + 1], 'a'
        mov byte [edi + 2], 's'
        mov byte [edi + 3], 'm'
        mov byte [edi + 4], 0
        mov esi, template_asm
        jmp .expand
.path_c:
        mov byte [edi], '.'
        mov byte [edi + 1], 'c'
        mov byte [edi + 2], 0
        mov esi, template_c

.expand:
        mov edi, tmpl_buf
.exp_loop:
        mov al, [esi]
        test al, al
        jz .exp_done
        cmp al, '@'
        jne .copy_char
        cmp byte [esi + 1], '@'
        jne .copy_char
        cmp byte [esi + 2], 'N'
        jne .copy_char
        cmp byte [esi + 3], 'A'
        jne .copy_char
        cmp byte [esi + 4], 'M'
        jne .copy_char
        cmp byte [esi + 5], 'E'
        jne .copy_char
        cmp byte [esi + 6], '@'
        jne .copy_char
        cmp byte [esi + 7], '@'
        jne .copy_char
        add esi, 8
        push esi
        mov esi, name_buf
.sub_name:
        mov al, [esi]
        test al, al
        jz .sub_done
        stosb
        inc esi
        jmp .sub_name
.sub_done:
        pop esi
        jmp .exp_loop
.copy_char:
        stosb
        inc esi
        jmp .exp_loop
.exp_done:
        mov ecx, edi
        sub ecx, tmpl_buf

        mov eax, SYS_FWRITE
        mov ebx, path
        mov edx, ecx
        mov ecx, tmpl_buf
        xor esi, esi
        int 0x80
        cmp eax, 0
        jl .write_err

        mov eax, SYS_PRINT
        mov ebx, msg_ok
        int 0x80
        mov eax, SYS_PRINT
        mov ebx, path
        int 0x80
        mov eax, SYS_PRINT
        cmp dword [c_mode], 0
        jne .msg_c
        mov ebx, msg_next_asm
        jmp .print_next
.msg_c:
        mov ebx, msg_next_c
.print_next:
        int 0x80
        cmp dword [c_mode], 0
        je .ok_done
        mov eax, SYS_PRINT
        mov ebx, path
        int 0x80
        mov eax, SYS_PRINT
        mov ebx, msg_next_tail
        int 0x80
.ok_done:
        xor ebx, ebx
        jmp .exit

.write_err:
        mov eax, SYS_PRINT
        mov ebx, msg_err
        int 0x80
        mov ebx, 1
        jmp .exit

.usage:
        mov eax, SYS_PRINT
        mov ebx, msg_usage
        int 0x80
        mov ebx, 1
.exit:
        mov eax, SYS_EXIT
        int 0x80

;-----------------------------------
template_asm:
        db '; @@NAME@@.asm - one-line description here', 10
        db '; Build on the host: nasm -f bin -Iprograms/ -o @@NAME@@.bin @@NAME@@.asm', 10
        db '; In-guest C programs: mkprog -c <name>, then tcc <name>.c', 10, 10
        db '%include "syscalls.inc"', 10, 10
        db 'start:', 10
        db '        mov eax, SYS_PRINT', 10
        db '        mov ebx, msg', 10
        db '        int 0x80', 10, 10
        db '        xor ebx, ebx', 10
        db '        mov eax, SYS_EXIT', 10
        db '        int 0x80', 10, 10
        db 'msg:    db "Hello from @@NAME@@!", 10, 0', 10, 0

template_c:
        db '// @@NAME@@.c - one-line description here', 10
        db '// Build and run: tcc @@NAME@@.c', 10, 10
        db 'int main() {', 10
        db '    puts("Hello from @@NAME@@!");', 10
        db '    return 0;', 10
        db '}', 10, 0

msg_usage:     db 'usage: mkprog <name> | mkprog -c <name>', 10, 0
msg_ok:        db 'wrote ', 0
msg_next_asm:  db 10, "edit it, then build it on the host with NASM (in-guest 'asm' is an instruction encoder).", 10, 0
msg_next_c:    db 10, 'edit it, then run: tcc ', 0
msg_next_tail: db 10, 0
msg_err:       db 'mkprog: write failed', 10, 0

c_mode:   dd 0
argbuf:   times 512 db 0
name_buf: times 128 db 0
path:     times 144 db 0
tmpl_buf: times 1024 db 0

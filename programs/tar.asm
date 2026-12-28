; tar.asm - Mellivora HBTAR flat archive utility (not POSIX tar).
; HBTAR1.0: magic[8], count[4], then name[256], size[4], data[size].
; Flat member names only; extraction refuses existing destinations.
%include "syscalls.inc"
HDR_SIZE        equ 12
ENTRY_NAME_LEN  equ 256
ENTRY_HDR_SIZE  equ 260
MAX_FILES       equ 8
MAX_FILE_SIZE   equ 65536
MAX_ARCHIVE     equ HDR_SIZE + MAX_FILES * (ENTRY_HDR_SIZE + MAX_FILE_SIZE)

start:
        mov eax, SYS_GETARGS
        mov ebx, arg_buf
        int 0x80
        test eax, eax
        jle usage
        mov esi, arg_buf
        call mv_next_arg
        jc usage
        test eax, eax
        jz usage
        cmp byte [eax], '-'
        jne .op
        inc eax
.op:
        cmp byte [eax], 0
        je usage
        cmp byte [eax+1], 0
        jne usage
        mov al, [eax]
        cmp al, 'c'
        je .save_op
        cmp al, 'x'
        je .save_op
        cmp al, 't'
        jne usage
.save_op:
        mov [operation], al
        call mv_next_arg
        jc usage
        test eax, eax
        jz usage
        mov edi, archive_name
        call copy_name
        jc usage
        cmp byte [operation], 'c'
        je create_archive
        call mv_next_arg
        jc usage
        test eax, eax
        jnz usage
        jmp read_archive

usage:
        mov ebx, usage_str
        jmp fail
read_error:
        mov ebx, err_read
        jmp fail
corrupt:
        mov ebx, err_corrupt
        jmp fail
write_error:
        mov ebx, err_write
        jmp fail
member_error:
        mov ebx, err_member
        jmp fail
exists_error:
        mov ebx, err_exists
        jmp fail
fail:
        mov eax, SYS_PRINT
        int 0x80
        mov eax, SYS_EXIT
        mov ebx, 1
        int 0x80
success:
        mov eax, SYS_EXIT
        xor ebx, ebx
        int 0x80

; Copy a nonempty token into a 256-byte name, without truncation.
copy_name:
        push esi
        push ecx
        mov esi, eax
        xor ecx, ecx
.loop:
        mov al, [esi+ecx]
        test al, al
        jz .end
        cmp ecx, 255
        jae .bad
        mov [edi+ecx], al
        inc ecx
        jmp .loop
.end:
        test ecx, ecx
        jz .bad
        mov byte [edi+ecx], 0
        clc
        jmp .return
.bad:
        stc
.return:
        pop ecx
        pop esi
        ret

; Validate flat, terminated archive member names. No traversal, absolute paths,
; control characters or backslash separators. EBX=name, CF=1 invalid.
member_valid:
        push eax
        push ecx
        xor ecx, ecx
.loop:
        cmp ecx, ENTRY_NAME_LEN
        jae .bad
        mov al, [ebx+ecx]
        test al, al
        jz .end
        cmp al, 32
        jb .bad
        cmp al, 127
        je .bad
        cmp al, '/'
        je .bad
        cmp al, 92
        je .bad
        inc ecx
        jmp .loop
.end:
        test ecx, ecx
        jz .bad
        cmp byte [ebx], '.'
        jne .ok
        cmp ecx, 1
        je .bad
        cmp ecx, 2
        jne .ok
        cmp byte [ebx+1], '.'
        je .bad
.ok:
        clc
        jmp .return
.bad:
        stc
.return:
        pop ecx
        pop eax
        ret

; Read up to EDX bytes using descriptor reads. EBX=path, ECX=buffer.
; Caller supplies limit+1 and rejects oversize. EAX=bytes or -1.
read_bounded:
        pushad
        mov [rb_dest], ecx
        mov [rb_limit], edx
        mov dword [rb_count], 0
        mov eax, SYS_OPEN
        xor ecx, ecx             ; O_RDONLY
        int 0x80
        test eax, eax
        js .error
        mov [rb_fd], eax
.loop:
        mov edx, [rb_limit]
        sub edx, [rb_count]
        jz .close_ok
        mov ecx, [rb_dest]
        add ecx, [rb_count]
        mov ebx, [rb_fd]
        mov eax, SYS_READ
        int 0x80
        test eax, eax
        js .close_error
        jz .close_ok
        add [rb_count], eax
        mov eax, [rb_count]
        cmp eax, [rb_limit]
        ja .close_error
        jmp .loop
.close_ok:
        mov eax, SYS_CLOSE
        mov ebx, [rb_fd]
        int 0x80
        mov eax, [rb_count]
        mov [esp+28], eax
        popad
        ret
.close_error:
        mov eax, SYS_CLOSE
        mov ebx, [rb_fd]
        int 0x80
.error:
        mov dword [esp+28], -1
        popad
        ret

create_archive:
        mov dword [archive_buf], 0x41544248   ; H B T A
        mov dword [archive_buf+4], 0x302e3152 ; R 1 . 0
        mov dword [entry_count], 0
        mov dword [write_cursor], archive_buf+HDR_SIZE
.next:
        call mv_next_arg
        jc usage
        test eax, eax
        jz .finish
        cmp dword [entry_count], MAX_FILES
        jae member_error
        mov edi, entry_name_buf
        call copy_name
        jc member_error
        mov ebx, entry_name_buf
        call member_valid
        jc member_error
        mov ecx, file_io_buf
        mov edx, MAX_FILE_SIZE+1
        call read_bounded
        test eax, eax
        js read_error
        cmp eax, MAX_FILE_SIZE
        ja member_error
        mov [file_io_size], eax
        push esi
        mov edi, [write_cursor]
        mov ecx, ENTRY_NAME_LEN
        xor eax, eax
        rep stosb
        sub edi, ENTRY_NAME_LEN
        mov esi, entry_name_buf
.copy:
        lodsb
        stosb
        test al, al
        jnz .copy
        mov edi, [write_cursor]
        add edi, ENTRY_NAME_LEN
        mov eax, [file_io_size]
        stosd
        mov ecx, eax
        mov esi, file_io_buf
        rep movsb
        mov [write_cursor], edi
        pop esi
        inc dword [entry_count]
        jmp .next
.finish:
        cmp dword [entry_count], 0
        je usage
        mov eax, [entry_count]
        mov [archive_buf+8], eax
        mov edx, [write_cursor]
        sub edx, archive_buf
        mov eax, SYS_FWRITE
        mov ebx, archive_name
        mov ecx, archive_buf
        mov esi, FTYPE_TEXT
        int 0x80
        test eax, eax
        js write_error
        mov eax, SYS_PRINT
        mov ebx, msg_created
        int 0x80
        jmp print_count

read_archive:
        mov ebx, archive_name
        mov ecx, archive_buf
        mov edx, MAX_ARCHIVE+1
        call read_bounded
        test eax, eax
        js read_error
        cmp eax, HDR_SIZE
        jb corrupt
        cmp eax, MAX_ARCHIVE
        ja corrupt
        add eax, archive_buf
        mov [archive_end], eax
        cmp dword [archive_buf], 0x41544248
        jne corrupt
        cmp dword [archive_buf+4], 0x302e3152
        jne corrupt
        mov eax, [archive_buf+8]
        cmp eax, MAX_FILES
        ja corrupt
        mov [entry_count], eax
        mov esi, archive_buf+HDR_SIZE
        xor ecx, ecx
.validate:
        cmp ecx, [entry_count]
        jae .validated
        mov edx, [archive_end]
        sub edx, esi
        jc corrupt
        cmp edx, ENTRY_HDR_SIZE
        jb corrupt
        mov ebx, esi
        call member_valid
        jc corrupt
        mov eax, [esi+ENTRY_NAME_LEN]
        cmp eax, MAX_FILE_SIZE
        ja corrupt
        add eax, ENTRY_HDR_SIZE
        cmp eax, edx
        ja corrupt
        mov [entry_ptrs+ecx*4], esi
        add esi, eax
        inc ecx
        jmp .validate
.validated:
        cmp esi, [archive_end]
        jne corrupt
        cmp byte [operation], 't'
        je list_archive

; Preflight all names before extracting. Refuse existing files and duplicate
; archive entries; a later I/O failure is reported, not treated as success.
extract_archive:
        mov dword [index], 0
.preflight:
        mov eax, [index]
        cmp eax, [entry_count]
        jae .write_begin
        mov ebx, [entry_ptrs+eax*4]
        xor ecx, ecx
        mov eax, SYS_STAT
        int 0x80
        cmp eax, -1
        jne exists_error
        xor edx, edx
.duplicate:
        cmp edx, [index]
        jae .next_check
        mov eax, [index]
        mov esi, [entry_ptrs+eax*4]
        mov edi, [entry_ptrs+edx*4]
.compare:
        lodsb
        cmp al, [edi]
        jne .different
        inc edi
        test al, al
        jz corrupt
        jmp .compare
.different:
        inc edx
        jmp .duplicate
.next_check:
        inc dword [index]
        jmp .preflight
.write_begin:
        mov dword [index], 0
.write:
        mov eax, [index]
        cmp eax, [entry_count]
        jae .done
        mov ebx, [entry_ptrs+eax*4]
        lea ecx, [ebx+ENTRY_HDR_SIZE]
        mov edx, [ebx+ENTRY_NAME_LEN]
        mov eax, SYS_FWRITE
        mov esi, FTYPE_TEXT
        int 0x80
        test eax, eax
        js write_error
        inc dword [index]
        jmp .write
.done:
        mov eax, SYS_PRINT
        mov ebx, msg_extracted
        int 0x80
        jmp print_count

list_archive:
        mov eax, SYS_PRINT
        mov ebx, list_hdr
        int 0x80
        mov dword [index], 0
.loop:
        mov eax, [index]
        cmp eax, [entry_count]
        jae print_count
        mov ebx, [entry_ptrs+eax*4]
        mov eax, SYS_PRINT
        int 0x80
        mov eax, SYS_PRINT
        mov ebx, size_open
        int 0x80
        mov eax, [index]
        mov eax, [entry_ptrs+eax*4]
        mov eax, [eax+ENTRY_NAME_LEN]
        call print_dec
        mov eax, SYS_PRINT
        mov ebx, size_close
        int 0x80
        inc dword [index]
        jmp .loop
print_count:
        mov eax, [entry_count]
        call print_dec
        mov eax, SYS_PRINT
        mov ebx, msg_files
        int 0x80
        jmp success

%include "lib/argtail.inc"

usage_str:      db "Usage: tar c|x|t archive.tar [flat files...]", 10, 0
msg_created:    db "Created archive with ", 0
msg_extracted:  db "Extracted ", 0
list_hdr:       db "Contents:", 10, 0
size_open:      db " (", 0
size_close:     db " bytes)", 10, 0
msg_files:      db " file(s)", 10, 0
err_read:       db "tar: cannot read archive or input", 10, 0
err_corrupt:    db "tar: invalid or corrupt HBTAR archive", 10, 0
err_write:      db "tar: write failed", 10, 0
err_member:     db "tar: invalid member name, count or size", 10, 0
err_exists:     db "tar: destination exists; extraction refused", 10, 0
operation:      db 0
arg_buf:        times 512 db 0
archive_name:   times 256 db 0
entry_name_buf: times ENTRY_NAME_LEN db 0
entry_count:    dd 0
file_io_size:   dd 0
write_cursor:   dd 0
archive_end:    dd 0
index:          dd 0
entry_ptrs:     times MAX_FILES dd 0
rb_fd:          dd 0
rb_dest:        dd 0
rb_limit:       dd 0
rb_count:       dd 0
file_io_buf:    times MAX_FILE_SIZE+1 db 0
archive_buf:    times MAX_ARCHIVE+1 db 0

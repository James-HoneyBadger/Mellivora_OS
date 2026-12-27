; SPDX-License-Identifier: GPL-3.0-only
; G3 local HBFS command adapters. No VFS routing, wildcard or executable
; launch. All storage continues through the controlled ATA RAM gates.
; Names are deliberately restricted to one component, 1..63 characters.
atv1_name:
        push eax
        push ecx
        xor ecx, ecx
.scan:
        mov al, [esi]
        test al, al
        jz .end
        cmp al, ' '
        je .end
        cmp ecx, 63
        jae .bad
        cmp al, '0'
        jb .punct
        cmp al, '9'
        jbe .copy
        cmp al, 'A'
        jb .punct
        cmp al, 'Z'
        jbe .copy
        cmp al, 'a'
        jb .punct
        cmp al, 'z'
        jbe .copy
.punct:
        cmp al, '_'
        je .copy
        cmp al, '-'
        je .copy
        cmp al, '.'
        jne .bad
        test ecx, ecx
        jz .bad
.copy:
        stosb
        inc esi
        inc ecx
        jmp .scan
.end:
        test ecx, ecx
        jz .bad
        mov byte [edi], 0
.spaces:
        cmp byte [esi], ' '
        jne .ok
        inc esi
        jmp .spaces
.ok:
        pop ecx
        pop eax
        clc
        ret
.bad:
        pop ecx
        pop eax
        stc
        ret

; Validate a single name and return the known local entry, if any.
atv1_one_name:
        mov edi, atv1_file1
        call atv1_name
        jc .bad
        cmp byte [esi], 0
        jne .bad
        mov esi, atv1_file1
        clc
        ret
.bad:
        stc
        ret

atv1_find:
        call hbfs_load_root_dir
        jc .bad
        call hbfs_find_file
        ret
.bad:
        stc
        ret

; Explicitly revalidate live device and current directory before commands.
atv1_runtime_gate:
        cmp dword [live_mode], 1
        jne .bad
        cmp dword [hbfs_mounted], 1
        jne .bad
        cmp dword [hbfs_read_only], 0
        jne .bad
        cmp dword [ata_cur_dev], ATA_RAM_SLOT
        jne .bad
        cmp dword [current_dir_lba], 0xFFFFFFFF
        je .bad
        clc
        ret
.bad:
        stc
        ret

atv1_usage_error:
        mov esi, atv1_usage_text
        jmp vga_print
atv1_file_error:
        mov esi, atv1_file_error_text
        jmp vga_print
atv1_file_exists:
        mov esi, atv1_exists_text
        jmp vga_print
atv1_file_ok:
        mov esi, atv1_saved_text
        jmp vga_print

atv1_mkdir:
        call atv1_runtime_gate
        jc atv1_file_error
        call atv1_one_name
        jc atv1_usage_error
        call hbfs_mkdir
        jc atv1_file_error
        jmp atv1_file_ok

; touch is non-destructive: never replaces an existing entry.
atv1_touch:
        call atv1_runtime_gate
        jc atv1_file_error
        call atv1_one_name
        jc atv1_usage_error
        call hbfs_load_root_dir
        jc atv1_file_error
        call hbfs_find_file
        jnc atv1_file_exists
        xor ecx, ecx
        mov edi, PROGRAM_BASE
        mov edx, FTYPE_TEXT
        call hbfs_create_file
        jc atv1_file_error
        jmp atv1_file_ok

; write NAME TEXT: maximum shell line size, no unbounded interactive editor.
; This deliberately refuses overwrites, including directories and archive files.
atv1_write:
        call atv1_runtime_gate
        jc atv1_file_error
        mov edi, atv1_file1
        call atv1_name
        jc atv1_usage_error
        cmp byte [esi], 0
        je atv1_usage_error
        mov [atv1_text_ptr], esi
        mov esi, atv1_file1
        call hbfs_load_root_dir
        jc atv1_file_error
        call hbfs_find_file
        jnc atv1_file_exists
        mov edi, PROGRAM_BASE
        mov esi, [atv1_text_ptr]
        xor ecx, ecx
.copy:
        lodsb
        test al, al
        jz .done
        stosb
        inc ecx
        cmp ecx, 79
        jb .copy
        jmp atv1_usage_error
.done:
        mov al, 10
        stosb
        inc ecx
        mov esi, atv1_file1
        mov edi, PROGRAM_BASE
        mov edx, FTYPE_TEXT
        call hbfs_create_file
        jc atv1_file_error
        jmp atv1_file_ok

; Read only normal text entries, with fixed 64 KiB size and allocation bounds.
atv1_read_text:
        call atv1_find
        jc .bad
        cmp byte [edi+DIRENT_TYPE], FTYPE_TEXT
        jne .bad
        cmp dword [edi+DIRENT_SIZE], 65536
        ja .bad
        cmp dword [edi+DIRENT_BLOCK_COUNT], 16
        ja .bad
        mov edi, PROGRAM_BASE
        call hbfs_read_file
        jc .bad
        cmp ecx, 65536
        ja .bad
        clc
        ret
.bad:
        stc
        ret

atv1_cat:
        call atv1_runtime_gate
        jc atv1_file_error
        call atv1_one_name
        jc atv1_usage_error
        call atv1_read_text
        jc atv1_file_error
        mov esi, PROGRAM_BASE
        ; Limit screen output to 4096 bytes; filter non-printable characters.
        cmp ecx, 4096
        jbe .loop_check
        mov ecx, 4096
.loop_check:
        test ecx, ecx
        jz .end
.loop:
        lodsb
        cmp al, 10
        je .emit
        cmp al, 9
        je .emit
        cmp al, 32
        jb .replace
        cmp al, 126
        jbe .emit
.replace:
        mov al, '.'
.emit:
        call vga_putchar
        loop .loop
.end:
        mov al, 10
        jmp vga_putchar

atv1_copy:
        call atv1_runtime_gate
        jc atv1_file_error
        mov edi, atv1_file1
        call atv1_name
        jc atv1_usage_error
        mov edi, atv1_file2
        call atv1_name
        jc atv1_usage_error
        cmp byte [esi], 0
        jne atv1_usage_error
        mov esi, atv1_file2
        call hbfs_load_root_dir
        jc atv1_file_error
        call hbfs_find_file
        jnc atv1_file_exists
        mov esi, atv1_file1
        call atv1_read_text
        jc atv1_file_error
        mov esi, atv1_file2
        mov edi, PROGRAM_BASE
        mov edx, FTYPE_TEXT
        call hbfs_create_file
        jc atv1_file_error
        jmp atv1_file_ok

atv1_rm:
        call atv1_runtime_gate
        jc atv1_file_error
        call atv1_one_name
        jc atv1_usage_error
        call atv1_find
        jc atv1_file_error
        cmp byte [edi+DIRENT_TYPE], FTYPE_TEXT
        jne atv1_file_error
        call hbfs_cwd_access_current
        test eax, eax
        jnz atv1_file_error
        mov esi, atv1_file1
        call atv1_find
        jc atv1_file_error
        call hbfs_delete_file_entry
        jc atv1_file_error
        jmp atv1_file_ok

atv1_stat:
        call atv1_runtime_gate
        jc atv1_file_error
        call atv1_one_name
        jc atv1_usage_error
        call atv1_find
        jc atv1_file_error
        mov esi, atv1_stat_label
        call vga_print
        mov esi, atv1_file1
        call vga_print
        mov esi, atv1_stat_size
        call vga_print
        mov eax, [edi+DIRENT_SIZE]
        call vga_print_dec
        mov esi, atv1_stat_bytes
        jmp vga_print

atv1_df:
        call atv1_runtime_gate
        jc atv1_file_error
        call hbfs_load_bitmap
        jc atv1_file_error
        mov eax, 65536-HBFS_DATA_START
        shr eax, 3
        mov ebx, eax
        xor edx, edx
        xor ecx, ecx
.count:
        bt dword [hbfs_bitmap_buf], ecx
        jc .used
        inc edx
.used:
        inc ecx
        cmp ecx, ebx
        jb .count
        push edx
        mov esi, atv1_df_text
        call vga_print
        pop eax
        shl eax, 2
        call vga_print_dec
        mov esi, atv1_df_kib
        jmp vga_print

atv1_sysinfo:
        mov esi, atv1_sys_text
        call vga_print
        mov esi, cpu_vendor
        call vga_print
        mov al, 10
        call vga_putchar
        mov esi, atv1_display_text
        call vga_print
        mov eax, [BOOTINFO_BASE+0x38]
        call vga_print_dec
        mov al, 'x'
        call vga_putchar
        mov eax, [BOOTINFO_BASE+0x3C]
        call vga_print_dec
        mov al, 10
        jmp vga_putchar

atv1_usage_text: db "Use a local name (letters, digits, . _ -). See help.",10,0
atv1_file_error_text: db "RAM FILE OPERATION FAILED",10,0
atv1_exists_text: db "NAME ALREADY EXISTS - NOT OVERWRITTEN",10,0
atv1_saved_text: db "RAM FILE OPERATION OK",10,0
atv1_stat_label: db "Name: ",0
atv1_stat_size: db 10,"Size: ",0
atv1_stat_bytes: db " bytes",10,0
atv1_df_text: db "HBFS RAM volume: 32 MiB",10,"Free: ",0
atv1_df_kib: db " KiB",10,0
atv1_sys_text: db "Mellivora/OS | Apple TV 1 | G3 RAM runtime",10,"CPU: ",0
atv1_display_text: db "HDMI: ",0
atv1_file1: times 64 db 0
atv1_file2: times 64 db 0
atv1_text_ptr: dd 0

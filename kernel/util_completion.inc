shell_tab_complete:
        push eax
        push ebx
        push edx
        push esi
        push edi
        push ebp
        mov byte [line_buffer + ecx], 0
        mov [.tc_count], ecx

        ; Determine if we're completing the first word (command) or argument (file)
        ; If line_buffer has no space, we're on the first word
        mov esi, line_buffer
        xor eax, eax
.tc_check_space:
        mov al, [esi]
        cmp al, 0
        je .tc_first_word       ; No space found — completing command
        cmp al, ' '
        je .tc_file_word        ; Space found — completing filename argument
        inc esi
        jmp .tc_check_space

.tc_first_word:
        ; Complete against built-in commands + filesystem entries
        xor ebx, ebx           ; Match count
        xor ebp, ebp           ; Last match pointer

        ; Scan the shared command table
        mov esi, cmd_table
.tc_cmd_scan:
        mov edx, [esi]
        test edx, edx
        jz .tc_cmd_scan_done
        ; Compare prefix
        push esi
        mov esi, line_buffer
        mov edi, edx
.tc_cmd_cmp:
        mov al, [esi]
        cmp al, 0
        je .tc_cmd_match
        cmp al, [edi]
        jne .tc_cmd_no
        inc esi
        inc edi
        jmp .tc_cmd_cmp
.tc_cmd_match:
        pop esi
        inc ebx
        mov ebp, edx            ; Last match = command string
        add esi, CMD_ENTRY_SIZE
        jmp .tc_cmd_scan
.tc_cmd_no:
        pop esi
        add esi, CMD_ENTRY_SIZE
        jmp .tc_cmd_scan
.tc_cmd_scan_done:

        ; Also scan current directory for files
        push ebx
        push ebp
        call hbfs_load_root_dir
        pop ebp
        pop ebx
        mov edi, hbfs_dir_buf
        call hbfs_get_max_entries
        mov edx, eax
.tc_fscan:
        cmp edx, 0
        je .tc_first_result
        cmp byte [edi + DIRENT_TYPE], FTYPE_FREE
        je .tc_fnext
        push esi
        push edi
        mov esi, line_buffer
.tc_fcmp:
        mov al, [esi]
        cmp al, 0
        je .tc_fmatch
        cmp al, [edi]
        jne .tc_fno
        inc esi
        inc edi
        jmp .tc_fcmp
.tc_fmatch:
        pop edi
        pop esi
        inc ebx
        mov ebp, edi
        jmp .tc_fnext
.tc_fno:
        pop edi
        pop esi
.tc_fnext:
        add edi, HBFS_DIR_ENTRY_SIZE
        dec edx
        jmp .tc_fscan

.tc_first_result:
        cmp ebx, 0
        je .tc_done
        cmp ebx, 1
        je .tc_single
        ; Multiple matches — display them
        mov al, 0x0A
        call vga_putchar

        ; Show built-in command matches
        mov esi, cmd_table
.tc_show_cmd:
        mov edx, [esi]
        test edx, edx
        jz .tc_show_files
        push esi
        mov esi, line_buffer
        mov edi, edx
.tc_sc_cmp:
        mov al, [esi]
        cmp al, 0
        je .tc_sc_yes
        cmp al, [edi]
        jne .tc_sc_no
        inc esi
        inc edi
        jmp .tc_sc_cmp
.tc_sc_yes:
        pop esi
        push esi
        mov esi, edx
        call vga_print
        mov al, ' '
        call vga_putchar
        call vga_putchar
        pop esi
        add esi, CMD_ENTRY_SIZE
        jmp .tc_show_cmd
.tc_sc_no:
        pop esi
        add esi, CMD_ENTRY_SIZE
        jmp .tc_show_cmd

.tc_show_files:
        ; Show filesystem matches
        mov edi, hbfs_dir_buf
        call hbfs_get_max_entries
        mov edx, eax
.tc_sf_loop:
        cmp edx, 0
        je .tc_reprint
        cmp byte [edi + DIRENT_TYPE], FTYPE_FREE
        je .tc_sf_next
        push esi
        push edi
        mov esi, line_buffer
.tc_sf_cmp:
        mov al, [esi]
        cmp al, 0
        je .tc_sf_yes
        cmp al, [edi]
        jne .tc_sf_no
        inc esi
        inc edi
        jmp .tc_sf_cmp
.tc_sf_yes:
        pop edi
        pop esi
        push esi
        mov esi, edi
        call vga_print
        mov al, ' '
        call vga_putchar
        call vga_putchar
        pop esi
        jmp .tc_sf_next
.tc_sf_no:
        pop edi
        pop esi
.tc_sf_next:
        add edi, HBFS_DIR_ENTRY_SIZE
        dec edx
        jmp .tc_sf_loop

        jmp .tc_reprint

.tc_file_word:
        ; Completing a filename argument (after first space)
        ; Find the last word start (after last space)
        mov esi, line_buffer
        mov edi, esi            ; Last word start
.tc_find_last:
        mov al, [esi]
        cmp al, 0
        je .tc_found_last
        cmp al, ' '
        jne .tc_fl_next
        lea edi, [esi + 1]     ; Word starts after space
.tc_fl_next:
        inc esi
        jmp .tc_find_last
.tc_found_last:
        ; EDI = start of last word in line_buffer
        mov [.tc_word_start], edi

        ; Scan current directory for matches
        push ebx
        push ebp
        call hbfs_load_root_dir
        pop ebp
        pop ebx
        xor ebx, ebx           ; Match count
        xor ebp, ebp           ; Last match

        mov edi, hbfs_dir_buf
        call hbfs_get_max_entries
        mov edx, eax
.tc_af_scan:
        cmp edx, 0
        je .tc_af_result
        cmp byte [edi + DIRENT_TYPE], FTYPE_FREE
        je .tc_af_next
        push esi
        push edi
        mov esi, [.tc_word_start]
.tc_af_cmp:
        mov al, [esi]
        cmp al, 0
        je .tc_af_match
        cmp al, [edi]
        jne .tc_af_no
        inc esi
        inc edi
        jmp .tc_af_cmp
.tc_af_match:
        pop edi
        pop esi
        inc ebx
        mov ebp, edi
        jmp .tc_af_next
.tc_af_no:
        pop edi
        pop esi
.tc_af_next:
        add edi, HBFS_DIR_ENTRY_SIZE
        dec edx
        jmp .tc_af_scan

.tc_af_result:
        cmp ebx, 0
        je .tc_done
        cmp ebx, 1
        je .tc_af_single

        ; Multiple matches — show them
        mov al, 0x0A
        call vga_putchar
        mov edi, hbfs_dir_buf
        call hbfs_get_max_entries
        mov edx, eax
.tc_af_show:
        cmp edx, 0
        je .tc_reprint
        cmp byte [edi + DIRENT_TYPE], FTYPE_FREE
        je .tc_af_snext
        push esi
        push edi
        mov esi, [.tc_word_start]
.tc_af_scmp:
        mov al, [esi]
        cmp al, 0
        je .tc_af_syes
        cmp al, [edi]
        jne .tc_af_sno
        inc esi
        inc edi
        jmp .tc_af_scmp
.tc_af_syes:
        pop edi
        pop esi
        push esi
        mov esi, edi
        call vga_print
        mov al, ' '
        call vga_putchar
        call vga_putchar
        pop esi
        jmp .tc_af_snext
.tc_af_sno:
        pop edi
        pop esi
.tc_af_snext:
        add edi, HBFS_DIR_ENTRY_SIZE
        dec edx
        jmp .tc_af_show

.tc_af_single:
        ; Complete the single match
        mov esi, ebp
        ; Skip past the prefix already typed
        mov edi, [.tc_word_start]
.tc_af_skip:
        cmp byte [edi], 0
        je .tc_af_type
        inc esi
        inc edi
        jmp .tc_af_skip
.tc_af_type:
        mov ecx, [.tc_count]
.tc_af_copy:
        cmp ecx, LINE_BUFFER_SIZE - 2   ; -2: reserve room for trailing space + NUL
        jge .tc_af_space
        lodsb
        cmp al, 0
        je .tc_af_space
        mov [line_buffer + ecx], al
        inc ecx
        call vga_putchar
        jmp .tc_af_copy
.tc_af_space:
        mov byte [line_buffer + ecx], ' '
        inc ecx
        mov al, ' '
        call vga_putchar
        mov [.tc_count], ecx
        jmp .tc_done

.tc_reprint:
        mov al, 0x0A
        call vga_putchar
        push esi
        mov byte [vga_color], COLOR_PROMPT
        mov esi, shell_prompt_pre
        call vga_print
        ; Build and print full CWD path
        mov edi, path_search_buf
        call build_cwd_path
        mov esi, path_search_buf
        call vga_print
        mov esi, shell_prompt_post
        call vga_print
        call vga_reset_color
        mov esi, line_buffer
        call vga_print
        pop esi
        jmp .tc_done
.tc_single:
        mov esi, ebp
        mov ecx, [.tc_count]
        add esi, ecx
.tc_type:
        cmp ecx, LINE_BUFFER_SIZE - 2   ; -2: reserve room for trailing space + NUL
        jge .tc_space
        lodsb
        cmp al, 0
        je .tc_space
        mov [line_buffer + ecx], al
        inc ecx
        call vga_putchar
        jmp .tc_type
.tc_space:
        mov byte [line_buffer + ecx], ' '
        inc ecx
        mov al, ' '
        call vga_putchar
        mov [.tc_count], ecx
.tc_done:
        mov ecx, [.tc_count]
        pop ebp
        pop edi
        pop esi
        pop edx
        pop ebx
        pop eax
        ret
.tc_count: dd 0
.tc_word_start: dd 0


;=======================================================================
; UTILITY: String copy ESI -> EDI
;=======================================================================

;=======================================================================
; UTILITY: Build full CWD path into buffer
; EDI = destination buffer (must be >= 4096 bytes)
; Writes null-terminated full path like "/a/b/c" or "/"
;=======================================================================
PATH_BUF_MAX    equ 4095        ; Max chars (reserve 1 for null)

build_cwd_path:
        push esi
        push ecx
        push eax
        push ebx
        push edx
        mov edx, edi            ; save buffer start
        lea ebx, [edi + PATH_BUF_MAX] ; ebx = one-past-last writable byte

        ; If at root, just write "/"
        cmp dword [dir_depth], 0
        jne .bcp_build
        mov byte [edi], '/'
        mov byte [edi + 1], 0
        jmp .bcp_done

.bcp_build:
        xor ecx, ecx           ; stack index
.bcp_loop:
        cmp ecx, [dir_depth]
        jge .bcp_current
        mov eax, ecx
        imul eax, DIR_STACK_ENTRY_SIZE
        lea esi, [dir_stack + eax + 8]
        ; Skip root "/" entry
        cmp byte [esi], '/'
        jne .bcp_add_comp
        inc ecx
        jmp .bcp_loop
.bcp_add_comp:
        cmp edi, ebx
        jge .bcp_trunc
        mov byte [edi], '/'
        inc edi
.bcp_cp_stack:
        cmp edi, ebx
        jge .bcp_trunc
        lodsb
        cmp al, 0
        je .bcp_stack_done
        stosb
        jmp .bcp_cp_stack
.bcp_stack_done:
        inc ecx
        jmp .bcp_loop

.bcp_current:
        ; Append current directory
        cmp edi, ebx
        jge .bcp_trunc
        mov byte [edi], '/'
        inc edi
        mov esi, current_dir_name
.bcp_cp_cur:
        cmp edi, ebx
        jge .bcp_trunc
        lodsb
        stosb
        cmp al, 0
        jne .bcp_cp_cur
        ; Null terminator already written
        jmp .bcp_done

.bcp_trunc:
        mov byte [edi], 0      ; Force null-terminate at limit

.bcp_done:
        pop edx
        pop ebx
        pop eax
        pop ecx
        pop esi
        ret

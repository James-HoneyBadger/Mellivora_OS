cmd_echo:
        pushad
        mov edi, expand_buf
        call env_expand
        mov esi, expand_buf
        call vga_print
        ; Check for -n flag (suppress newline)
        mov eax, 13             ; 'n' - 'a'
        call test_flag
        jc .echo_done
        mov al, 0x0A
        call vga_putchar
.echo_done:
        popad
        ret

;---------------------------------------
; Command: wc - Count lines, words, bytes
; Flags: -l  show only line count
;        -w  show only word count
;        -c  show only byte count
;        (no flags = show all three)
;---------------------------------------
cmd_wc_file:
        pushad
        cmp byte [esi], 0
        jne .wc_from_file
        call shell_use_stdin_as_input
        jc .wc_usage
        jmp .wc_loaded
.wc_from_file:
        mov edi, PROGRAM_BASE
        call hbfs_read_file
        jc .wc_nf
.wc_loaded:
        mov [.wc_bytes], ecx
        mov esi, PROGRAM_BASE
        xor ebx, ebx
        xor edx, edx
        xor ebp, ebp
.wc_loop:
        cmp ecx, 0
        je .wc_print
        dec ecx
        lodsb
        cmp al, 0x0A
        jne .wc_nnl
        inc ebx
.wc_nnl:
        cmp al, ' '
        je .wc_sp
        cmp al, 0x09
        je .wc_sp
        cmp al, 0x0A
        je .wc_sp
        cmp al, 0x0D
        je .wc_sp
        cmp ebp, 0
        jne .wc_loop
        mov ebp, 1
        inc edx
        jmp .wc_loop
.wc_sp:
        xor ebp, ebp
        jmp .wc_loop
.wc_print:
        ; Check if any specific flag is set
        mov eax, 11             ; 'l' - 'a'
        call test_flag
        jc .wc_only_lines
        mov eax, 22             ; 'w' - 'a'
        call test_flag
        jc .wc_only_words
        mov eax, 2              ; 'c' - 'a'
        call test_flag
        jc .wc_only_bytes
        ; No flags - print all
        push edx
        mov eax, ebx
        call vga_print_dec
        mov al, ' '
        call vga_putchar
        pop eax
        call vga_print_dec
        mov al, ' '
        call vga_putchar
        mov eax, [.wc_bytes]
        call vga_print_dec
        mov al, 0x0A
        call vga_putchar
        popad
        ret
.wc_only_lines:
        mov eax, ebx
        call vga_print_dec
        mov al, 0x0A
        call vga_putchar
        popad
        ret
.wc_only_words:
        mov eax, edx
        call vga_print_dec
        mov al, 0x0A
        call vga_putchar
        popad
        ret
.wc_only_bytes:
        mov eax, [.wc_bytes]
        call vga_print_dec
        mov al, 0x0A
        call vga_putchar
        popad
        ret
.wc_usage:
        call vga_set_error
        mov esi, msg_need_filename
        call vga_print
        call vga_reset_color
        popad
        ret
.wc_nf:
        call vga_set_error
        mov esi, msg_not_found
        call vga_print
        call vga_reset_color
        popad
        ret
.wc_bytes: dd 0

;---------------------------------------
; Command: find - Search for pattern in file
; Flags: -i  case-insensitive matching
;        -c  count matches only (don't print lines)
;        -n  print line numbers (default: on, this is for compat)
;---------------------------------------
cmd_find_file:
        pushad
        mov edi, filename_buf
        mov ecx, 255
        call copy_word_n
        call skip_spaces
        push esi
        mov edi, PROGRAM_BASE
        call hbfs_read_file
        pop esi
        jc .find_nf
        mov byte [PROGRAM_BASE + ecx], 0
        mov esi, PROGRAM_BASE
        xor ebx, ebx           ; line counter
        xor ebp, ebp           ; match counter
.find_line:
        inc ebx
        mov edi, esi
.find_eol:
        cmp byte [esi], 0
        je .find_end
        cmp byte [esi], 0x0A
        je .found_eol
        inc esi
        jmp .find_eol
.found_eol:
        mov byte [esi], 0
        push esi
        mov esi, edi
        ; Check for -i flag (case-insensitive)
        mov eax, 8              ; 'i' - 'a'
        call test_flag
        jc .find_ci
        call str_find_substr
        jmp .find_checked
.find_ci:
        call str_find_substr_ci
.find_checked:
        pop esi
        jc .find_nxt
        inc ebp
        ; Check for -c flag (count only)
        mov eax, 2              ; 'c' - 'a'
        call test_flag
        jc .find_nxt
        push esi
        push edi
        call vga_set_info
        mov eax, ebx
        call vga_print_dec
        mov al, ':'
        call vga_putchar
        call vga_reset_color
        mov esi, edi
        call vga_print
        mov al, 0x0A
        call vga_putchar
        pop edi
        pop esi
.find_nxt:
        mov byte [esi], 0x0A
        inc esi
        jmp .find_line
.find_end:
        cmp edi, esi
        je .find_done2
        push esi
        mov esi, edi
        ; Check for -i flag
        mov eax, 8
        call test_flag
        jc .find_end_ci
        call str_find_substr
        jmp .find_end_checked
.find_end_ci:
        call str_find_substr_ci
.find_end_checked:
        pop esi
        jc .find_done2
        inc ebp
        mov eax, 2              ; -c
        call test_flag
        jc .find_done2
        call vga_set_info
        mov eax, ebx
        call vga_print_dec
        mov al, ':'
        call vga_putchar
        call vga_reset_color
        mov esi, edi
        call vga_print
        mov al, 0x0A
        call vga_putchar
.find_done2:
        ; If -c flag, print match count
        mov eax, 2
        call test_flag
        jnc .find_exit
        mov eax, ebp
        call vga_print_dec
        mov al, 0x0A
        call vga_putchar
.find_exit:
        popad
        ret
.find_nf:
        call vga_set_error
        mov esi, msg_not_found
        call vga_print
        call vga_reset_color
        popad
        ret

; Substring search: find filename_buf in string at ESI
; Returns: CF clear=found, CF set=not found
str_find_substr:
        push esi
        push edi
.sfs_loop:
        cmp byte [esi], 0
        je .sfs_no
        push esi
        mov edi, filename_buf
.sfs_cmp:
        cmp byte [edi], 0
        je .sfs_yes
        mov al, [esi]
        cmp al, 0
        je .sfs_cmpfail
        cmp al, [edi]
        jne .sfs_cmpfail
        inc esi
        inc edi
        jmp .sfs_cmp
.sfs_yes:
        pop esi
        pop edi
        pop esi
        clc
        ret
.sfs_cmpfail:
        pop esi
        inc esi
        jmp .sfs_loop
.sfs_no:
        pop edi
        pop esi
        stc
        ret

; Case-insensitive substring search: find filename_buf in string at ESI
; Returns: CF clear=found, CF set=not found
str_find_substr_ci:
        push esi
        push edi
.sfci_loop:
        cmp byte [esi], 0
        je .sfci_no
        push esi
        mov edi, filename_buf
.sfci_cmp:
        cmp byte [edi], 0
        je .sfci_yes
        mov al, [esi]
        cmp al, 0
        je .sfci_fail
        mov ah, [edi]
        ; Lowercase both
        cmp al, 'A'
        jl .sfci_a_ok
        cmp al, 'Z'
        jg .sfci_a_ok
        or al, 0x20
.sfci_a_ok:
        cmp ah, 'A'
        jl .sfci_b_ok
        cmp ah, 'Z'
        jg .sfci_b_ok
        or ah, 0x20
.sfci_b_ok:
        cmp al, ah
        jne .sfci_fail
        inc esi
        inc edi
        jmp .sfci_cmp
.sfci_yes:
        pop esi
        pop edi
        pop esi
        clc
        ret
.sfci_fail:
        pop esi
        inc esi
        jmp .sfci_loop
.sfci_no:
        pop edi
        pop esi
        stc
        ret

cmd_append_file:
        pushad
        mov edi, filename_buf
        mov ecx, 255
        call copy_word_n
        push esi
        mov esi, filename_buf
        mov edi, PROGRAM_BASE
        call hbfs_read_file
        jc .app_new
        mov [.app_sz], ecx
        jmp .app_prompt
.app_new:
        mov dword [.app_sz], 0
        mov byte [last_file_type], FTYPE_FREE
.app_prompt:
        pop esi
        mov esi, msg_write_prompt
        call vga_print
.app_rdln:
        mov edi, temp_line_buf
        xor ecx, ecx
.app_ch:
        call kb_getchar
        cmp al, 0x0D
        je .app_eol
        cmp al, 0x0A
        je .app_eol
        cmp al, 0x08
        je .app_bs
        mov [edi], al
        inc edi
        inc ecx
        call vga_putchar
        jmp .app_ch
.app_bs:
        or ecx, ecx
        jz .app_ch
        dec edi
        dec ecx
        mov al, 0x08
        call vga_putchar
        jmp .app_ch
.app_eol:
        mov byte [edi], 0
        mov al, 0x0A
        call vga_putchar
        cmp ecx, 0
        je .app_save
        mov esi, temp_line_buf
        mov edi, PROGRAM_BASE
        add edi, [.app_sz]
.app_cp:
        lodsb
        stosb
        cmp al, 0
        jne .app_cp
        dec edi
        mov byte [edi], 0x0A
        inc edi
        sub edi, PROGRAM_BASE
        mov [.app_sz], edi
        jmp .app_rdln
.app_save:
        mov esi, filename_buf
        mov ecx, [.app_sz]
        mov edi, PROGRAM_BASE
        ; Preserve file type if existing, else default to text
        movzx edx, byte [last_file_type]
        cmp edx, FTYPE_FREE
        jne .app_type_ok
        mov edx, FTYPE_TEXT
.app_type_ok:
        call hbfs_create_file
        jc .app_err
        mov esi, msg_saved
        call vga_print
        popad
        ret
.app_err:
        call vga_set_error
        mov esi, msg_write_err
        call vga_print
        call vga_reset_color
        popad
        ret
.app_sz: dd 0

cmd_date_show:
        pushad
        call rtc_read_time
        movzx eax, byte [rtc_century]
        imul eax, 100
        movzx ecx, byte [rtc_year]
        add eax, ecx
        call vga_print_dec
        mov al, '-'
        call vga_putchar
        movzx eax, byte [rtc_month]
        call .p2d
        mov al, '-'
        call vga_putchar
        movzx eax, byte [rtc_day]
        call .p2d
        mov al, ' '
        call vga_putchar
        movzx eax, byte [rtc_hour]
        call .p2d
        mov al, ':'
        call vga_putchar
        movzx eax, byte [rtc_min]
        call .p2d
        mov al, ':'
        call vga_putchar
        movzx eax, byte [rtc_sec]
        call .p2d
        mov al, 0x0A
        call vga_putchar
        popad
        ret
.p2d:
        cmp eax, 10
        jge .p2d_ok
        push eax
        mov al, '0'
        call vga_putchar
        pop eax
.p2d_ok:
        call vga_print_dec
        ret

;---------------------------------------
; cmd_date_set - Set date/time from command line
; ESI points to argument string: "YYYY-MM-DD HH:MM:SS"
; Also accepts: "HH:MM:SS" (date unchanged) or "YYYY-MM-DD" (time set to 00:00:00)
;---------------------------------------
cmd_date_set:
        pushad

        ; First read current RTC so unchanged fields are preserved
        call rtc_read_time

        ; Check if first char is digit
        cmp byte [esi], '0'
        jb .ds_usage
        cmp byte [esi], '9'
        ja .ds_usage

        ; Try to detect format: count digits before first non-digit
        push esi
        xor ecx, ecx
.ds_count:
        cmp byte [esi], '0'
        jb .ds_counted
        cmp byte [esi], '9'
        ja .ds_counted
        inc ecx
        inc esi
        jmp .ds_count
.ds_counted:
        pop esi

        ; If first separator is ':', this is time-only (HH:MM:SS)
        cmp byte [esi + ecx], ':'
        je .ds_time_only

        ; Parse YYYY-MM-DD
        call .ds_parse_num      ; YYYY
        mov ebx, eax
        ; Extract century and year
        xor edx, edx
        mov ecx, 100
        div ecx                 ; EAX = century, EDX = year
        mov [rtc_century], al
        mov [rtc_year], dl

        cmp byte [esi], '-'
        jne .ds_usage
        inc esi

        call .ds_parse_num      ; MM
        cmp eax, 1
        jb .ds_usage
        cmp eax, 12
        ja .ds_usage
        mov [rtc_month], al

        cmp byte [esi], '-'
        jne .ds_usage
        inc esi

        call .ds_parse_num      ; DD
        cmp eax, 1
        jb .ds_usage
        cmp eax, 31
        ja .ds_usage
        mov [rtc_day], al

        ; Check if time follows
        cmp byte [esi], ' '
        jne .ds_set_time_zero
        inc esi
        cmp byte [esi], '0'
        jb .ds_set_time_zero
        cmp byte [esi], '9'
        ja .ds_set_time_zero
        jmp .ds_parse_time

.ds_set_time_zero:
        mov byte [rtc_hour], 0
        mov byte [rtc_min], 0
        mov byte [rtc_sec], 0
        jmp .ds_write

.ds_time_only:
        ; Parse HH:MM:SS (date fields stay as current RTC)

.ds_parse_time:
        call .ds_parse_num      ; HH
        cmp eax, 23
        ja .ds_usage
        mov [rtc_hour], al

        cmp byte [esi], ':'
        jne .ds_usage
        inc esi

        call .ds_parse_num      ; MM
        cmp eax, 59
        ja .ds_usage
        mov [rtc_min], al

        ; Seconds are optional
        cmp byte [esi], ':'
        jne .ds_no_sec
        inc esi
        call .ds_parse_num      ; SS
        cmp eax, 59
        ja .ds_usage
        mov [rtc_sec], al
        jmp .ds_write

.ds_no_sec:
        mov byte [rtc_sec], 0

.ds_write:
        call rtc_write_time

        ; Show confirmation
        call vga_set_success
        mov esi, msg_date_set
        call vga_print
        call vga_reset_color
        call cmd_date_show
        popad
        ret

.ds_usage:
        call vga_set_error
        mov esi, msg_date_usage
        call vga_print
        call vga_reset_color
        popad
        ret

; Parse decimal number from ESI -> EAX, advance ESI past digits
.ds_parse_num:
        xor eax, eax
.ds_pn_loop:
        movzx ecx, byte [esi]
        cmp cl, '0'
        jb .ds_pn_done
        cmp cl, '9'
        ja .ds_pn_done
        imul eax, 10
        sub cl, '0'
        add eax, ecx
        inc esi
        jmp .ds_pn_loop
.ds_pn_done:
        ret

cmd_beep:
        pushad
        mov ebx, 1000
        mov ecx, 20
        call speaker_beep
        popad
        ret

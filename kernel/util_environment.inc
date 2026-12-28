env_get:
        pushad
        mov edi, env_table
        mov ecx, ENV_MAX
.eg_search:
        cmp byte [edi], 0
        je .eg_skip
        push esi
        push edi
.eg_cmp:
        mov al, [esi]
        cmp al, 0
        jne .eg_cont
        cmp byte [edi], '='
        je .eg_found
        jmp .eg_no
.eg_cont:
        cmp al, [edi]
        jne .eg_no
        inc esi
        inc edi
        jmp .eg_cmp
.eg_found:
        inc edi
        pop eax
        pop eax
        mov [esp + 28], edi
        popad
        ret
.eg_no:
        pop edi
        pop esi
.eg_skip:
        add edi, ENV_ENTRY_SIZE
        loop .eg_search
        popad
        xor eax, eax
        ret

;---------------------------------------
; env_get_var - Get environment variable value
; ESI = variable name (null-terminated)
; EDI = destination buffer for value
; Returns: CF=0 if found, CF=1 if not found
;---------------------------------------
env_get_var:
        push eax
        push esi
        push edi
        push ecx
        mov ecx, edi            ; save dest buffer
        call env_get
        ; env_get: on success EAX = value ptr, on failure EAX = 0
        test eax, eax
        jz .egv_not_found
        ; Copy value from EAX to our dest buffer
        mov esi, eax
        mov edi, ecx
.egv_copy:
        lodsb
        stosb
        cmp al, 0
        jne .egv_copy
        pop ecx
        pop edi
        pop esi
        pop eax
        clc
        ret
.egv_not_found:
        pop ecx
        pop edi
        pop esi
        pop eax
        stc
        ret

env_set_str:
        pushad
        mov edi, env_table
        mov ecx, ENV_MAX
        xor ebx, ebx
.es_scan:
        cmp byte [edi], 0
        jne .es_check
        cmp ebx, 0
        jne .es_next
        mov ebx, edi
        jmp .es_next
.es_check:
        push esi
        push edi
.es_cmp:
        mov al, [esi]
        cmp al, '='
        je .es_eq
        cmp al, 0
        je .es_eq
        cmp al, [edi]
        jne .es_nomatch
        inc esi
        inc edi
        jmp .es_cmp
.es_eq:
        cmp byte [edi], '='
        je .es_overwrite
.es_nomatch:
        pop edi
        pop esi
.es_next:
        add edi, ENV_ENTRY_SIZE
        loop .es_scan
        cmp ebx, 0
        je .es_full
        mov edi, ebx
        jmp .es_write
.es_overwrite:
        pop edi
        pop esi
.es_write:
        mov ecx, ENV_ENTRY_SIZE - 1
.es_copy:
        lodsb
        stosb
        cmp al, 0
        je .es_pad
        loop .es_copy
        mov byte [edi], 0
        jmp .es_done
.es_pad:
        xor al, al
        rep stosb
.es_done:
        popad
        ret
.es_full:
        popad
        ret

env_unset:
        pushad
        mov edi, env_table
        mov ecx, ENV_MAX
.eu_scan:
        cmp byte [edi], 0
        je .eu_skip
        push esi
        push edi
.eu_cmp:
        mov al, [esi]
        cmp al, 0
        jne .eu_cont
        cmp byte [edi], '='
        je .eu_found
        jmp .eu_no
.eu_cont:
        cmp al, [edi]
        jne .eu_no
        inc esi
        inc edi
        jmp .eu_cmp
.eu_found:
        pop edi
        pop esi
        push ecx
        mov ecx, ENV_ENTRY_SIZE / 4
        xor eax, eax
        rep stosd
        pop ecx
        popad
        ret
.eu_no:
        pop edi
        pop esi
.eu_skip:
        add edi, ENV_ENTRY_SIZE
        loop .eu_scan
        popad
        ret

env_expand:
        pushad
.ee_loop:
        lodsb
        cmp al, 0
        je .ee_done
        cmp al, '$'
        je .ee_var
        stosb
        jmp .ee_loop
.ee_var:
        ; $# — number of positional parameters
        cmp byte [esi], '#'
        je .ee_argc
        ; $* — all positional parameters
        cmp byte [esi], '*'
        je .ee_argall
        ; $0..$9 — one positional parameter ($0 is the function name)
        cmp byte [esi], '0'
        jb .ee_not_digit
        cmp byte [esi], '9'
        ja .ee_not_digit
        movzx eax, byte [esi]
        sub eax, '0'
        inc esi
        call ee_copy_arg
        jmp .ee_loop
.ee_argc:
        inc esi
        push esi
        mov eax, [func_argc]
        call vga_dec_to_str
        mov esi, dec_str_buf
.ee_argc_cp:
        lodsb
        test al, al
        jz .ee_argc_done
        stosb
        jmp .ee_argc_cp
.ee_argc_done:
        pop esi
        jmp .ee_loop
.ee_argall:
        inc esi
        push esi
        mov esi, func_arg_buf
.ee_argall_cp:
        lodsb
        test al, al
        jz .ee_argall_done
        stosb
        jmp .ee_argall_cp
.ee_argall_done:
        pop esi
        jmp .ee_loop
; $? — last exit code
.ee_not_digit:
        cmp byte [esi], '?'
        jne .ee_not_question
        inc esi
        push esi
        mov eax, [shell_prev_status]
        call vga_dec_to_str
        mov esi, dec_str_buf
.ee_q_cp:
        lodsb
        test al, al
        jz .ee_q_done
        stosb
        jmp .ee_q_cp
.ee_q_done:
        pop esi
        jmp .ee_loop
.ee_not_question:
        push edi
        mov edi, env_name_buf
.ee_rname:
        mov al, [esi]
        cmp al, 'A'
        jl .ee_name_end
        cmp al, 'z'
        jg .ee_name_end
        cmp al, '['
        jge .ee_chklow
        jmp .ee_namechar
.ee_chklow:
        cmp al, 'a'
        jl .ee_name_end
.ee_namechar:
        stosb
        inc esi
        jmp .ee_rname
.ee_name_end:
        mov byte [edi], 0
        pop edi
        push esi
        mov esi, env_name_buf
        call env_get
        pop esi
        cmp eax, 0
        je .ee_loop
        push esi
        mov esi, eax
.ee_cpval:
        lodsb
        cmp al, 0
        je .ee_cpvdone
        stosb
        jmp .ee_cpval
.ee_cpvdone:
        pop esi
        jmp .ee_loop
.ee_done:
        mov byte [edi], 0
        popad
        ret

;-----------------------------------------------------------------------
; ee_copy_arg - copy one positional parameter into EDI
;   In : EAX = index (0 = $0, 1 = $1, ...), EDI = destination
;   Out: EDI advanced past the copied text (a NUL is written)
;   Preserves EAX, EBX, ECX, ESI. Used by env_expand for $0..$9.
;-----------------------------------------------------------------------
ee_copy_arg:
        push eax
        push ebx
        push ecx
        push esi
        test eax, eax
        jz .eca_name
        mov esi, func_arg_buf
        mov ebx, eax
        dec ebx
.eca_skip:
        test ebx, ebx
        jz .eca_copy
.eca_seek_space:
        mov al, [esi]
        test al, al
        jz .eca_done
        inc esi
        cmp al, ' '
        jne .eca_seek_space
.eca_seek_word:
        mov al, [esi]
        cmp al, ' '
        jne .eca_skipped
        inc esi
        jmp .eca_seek_word
.eca_skipped:
        dec ebx
        jmp .eca_skip
.eca_name:
        mov esi, func_name_buf
.eca_copy:
        mov al, [esi]
        test al, al
        jz .eca_done
        cmp al, ' '
        je .eca_done
        stosb
        inc esi
        jmp .eca_copy
.eca_done:
        mov byte [edi], 0
        pop esi
        pop ecx
        pop ebx
        pop eax
        ret

;=======================================================================
; SUBDIRECTORY SUPPORT
;=======================================================================

; cd_internal: Change directory
; ESI = path string
; Returns: [esp+28] = 0 on success, -1 on failure
; Supports: "..", "/", single name, multi-component "a/b/c"

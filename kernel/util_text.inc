;=======================================================================
; UTILITY FUNCTIONS
;=======================================================================

; Detect file type from filename extension
; ESI = filename (preserved)
; Returns: EDX = file type (FTYPE_TEXT, FTYPE_EXEC, FTYPE_BATCH)
; Input EDX is used as default if no extension matched
detect_file_type:
        pushad
        ; Find end of filename and last '.'
        mov edi, esi
        xor ecx, ecx           ; Track position
        xor ebx, ebx           ; Last dot position (0 = none)
.dft_scan:
        mov al, [edi + ecx]
        cmp al, 0
        je .dft_check
        cmp al, '.'
        jne .dft_not_dot
        lea ebx, [edi + ecx + 1] ; EBX = pointer past the dot
.dft_not_dot:
        inc ecx
        jmp .dft_scan
.dft_check:
        cmp ebx, 0
        je .dft_done            ; No dot found, keep default EDX
        ; Compare extension (case insensitive)
        ; Check for .bat
        cmp byte [ebx], 'b'
        jne .dft_try_B
        cmp byte [ebx+1], 'a'
        jne .dft_done
        cmp byte [ebx+2], 't'
        jne .dft_done
        cmp byte [ebx+3], 0
        jne .dft_done
        mov dword [esp + 20], FTYPE_BATCH ; EDX in pushad frame
        jmp .dft_done
.dft_try_B:
        cmp byte [ebx], 'B'
        jne .dft_try_bin
        cmp byte [ebx+1], 'A'
        jne .dft_done
        cmp byte [ebx+2], 'T'
        jne .dft_done
        cmp byte [ebx+3], 0
        jne .dft_done
        mov dword [esp + 20], FTYPE_BATCH
        jmp .dft_done
.dft_try_bin:
        ; Check for .bin
        cmp byte [ebx], 'b'
        jne .dft_try_BIN
        cmp byte [ebx+1], 'i'
        jne .dft_done
        cmp byte [ebx+2], 'n'
        jne .dft_done
        cmp byte [ebx+3], 0
        jne .dft_done
        mov dword [esp + 20], FTYPE_EXEC
        jmp .dft_done
.dft_try_BIN:
        cmp byte [ebx], 'B'
        jne .dft_done
        cmp byte [ebx+1], 'I'
        jne .dft_done
        cmp byte [ebx+2], 'N'
        jne .dft_done
        cmp byte [ebx+3], 0
        jne .dft_done
        mov dword [esp + 20], FTYPE_EXEC
.dft_done:
        popad
        ret

;---------------------------------------
; parse_flags - Parse '-xyz' flag arguments from command line
; Input:  ESI = command line (after command name)
; Output: [cmd_flags] = bitmask of flags found (bits 0-25 = a-z)
;         [cmd_flag_num] = numeric value if -n N was present (0 if not)
;         ESI advanced past all flag arguments
; Flags are single letters after '-'. Multiple flags can be given:
;   -l -n 20    or    -ln 20
; '--' stops flag parsing (everything after is positional)
;---------------------------------------
parse_flags:
        pushad
        mov dword [cmd_flags], 0
        mov dword [cmd_flag_num], 0
.pf_loop:
        cmp byte [esi], '-'
        jne .pf_done
        cmp byte [esi + 1], 0   ; lone '-' is not a flag
        je .pf_done
        cmp byte [esi + 1], ' ' ; '-' followed by space is not a flag
        je .pf_done
        ; Check for '--' (end of flags)
        cmp byte [esi + 1], '-'
        jne .pf_parse
        add esi, 2              ; skip '--'
        call skip_spaces
        jmp .pf_done
.pf_parse:
        inc esi                 ; skip '-'
.pf_chars:
        movzx eax, byte [esi]
        cmp al, 0
        je .pf_next
        cmp al, ' '
        je .pf_next
        ; Is it a letter a-z?
        cmp al, 'a'
        jl .pf_try_upper
        cmp al, 'z'
        jg .pf_next
        sub al, 'a'
        bts [cmd_flags], eax
        inc esi
        ; If flag is 'n', read the next numeric arg
        cmp al, 'n' - 'a'
        je .pf_read_num_after
        jmp .pf_chars
.pf_try_upper:
        cmp al, 'A'
        jl .pf_next
        cmp al, 'Z'
        jg .pf_next
        sub al, 'A'
        bts [cmd_flags], eax    ; map to same bit as lowercase
        inc esi
        cmp al, 'n' - 'a'
        je .pf_read_num_after
        jmp .pf_chars
.pf_next:
        call skip_spaces
        jmp .pf_loop
.pf_read_num_after:
        ; Check if next char (after possible space) is a digit
        cmp byte [esi], ' '
        jne .pf_check_digit
        call skip_spaces
.pf_check_digit:
        cmp byte [esi], '0'
        jl .pf_chars
        cmp byte [esi], '9'
        jg .pf_chars
        ; Parse decimal number
        xor eax, eax
.pf_num:
        movzx ebx, byte [esi]
        sub ebx, '0'
        cmp ebx, 9
        ja .pf_num_done
        imul eax, 10
        add eax, ebx
        inc esi
        jmp .pf_num
.pf_num_done:
        mov [cmd_flag_num], eax
        jmp .pf_next
.pf_done:
        popad
        ret

; Test if flag bit is set. EAX = bit number (0='a', 1='b', etc.)
; Returns: CF set if flag is present
test_flag:
        bt [cmd_flags], eax
        ret

; Skip spaces in string at ESI
skip_spaces:
        cmp byte [esi], ' '
        jne .done
        inc esi
        jmp skip_spaces
.done:
        ret

; Copy word from ESI to EDI (stop at space or null)
; Advances ESI past the word
copy_word:
        lodsb
        cmp al, ' '
        je .done
        cmp al, 0
        je .done_null
        stosb
        jmp copy_word
.done:
        mov byte [edi], 0
        ret
.done_null:
        mov byte [edi], 0
        dec esi                 ; Put back the null
        ret

; Bounded copy word from ESI to EDI (stop at space, null, or ECX limit)
; Input:  ESI = source, EDI = destination, ECX = max bytes (excluding null)
; Advances ESI past the word; always null-terminates destination
copy_word_n:
        push ecx
.cwn_loop:
        cmp ecx, 0
        jle .cwn_limit
        lodsb
        cmp al, ' '
        je .cwn_space
        cmp al, 0
        je .cwn_null
        stosb
        dec ecx
        jmp .cwn_loop
.cwn_limit:
        ; Hit limit — skip remaining word chars in source
.cwn_skip:
        lodsb
        cmp al, ' '
        je .cwn_space
        cmp al, 0
        je .cwn_null
        jmp .cwn_skip
.cwn_space:
        mov byte [edi], 0
        pop ecx
        ret
.cwn_null:
        mov byte [edi], 0
        dec esi
        pop ecx
        ret

; Check for wildcard characters '*' or '?' in string at ESI
; Returns: CF set if wildcard exists
str_has_wildcards:
        push esi
.shw_loop:
        mov al, [esi]
        test al, al
        jz .shw_no
        cmp al, '*'
        je .shw_yes
        cmp al, '?'
        je .shw_yes
        inc esi
        jmp .shw_loop
.shw_yes:
        pop esi
        stc
        ret
.shw_no:
        pop esi
        clc
        ret

; Check for '*' in string at ESI
; Returns: CF set if found
; Preserves: ESI
str_has_asterisk:
        push esi
.sha_loop:
        mov al, [esi]
        test al, al
        jz .sha_no
        cmp al, '*'
        je .sha_yes
        inc esi
        jmp .sha_loop
.sha_yes:
        pop esi
        stc
        ret
.sha_no:
        pop esi
        clc
        ret

; Wildcard match
; ESI = pattern (supports '*' and '?')
; EDI = candidate string
; Returns: CF set if match, CF clear if not
wildcard_match:
        push eax
        push ebx
        push edx

        mov dword [wild_star_pat], 0
        mov dword [wild_star_txt], 0

.wm_loop:
        mov al, [esi]
        mov bl, [edi]

        cmp al, '*'
        jne .wm_not_star
        mov [wild_star_pat], esi
        mov [wild_star_txt], edi
        inc esi
        jmp .wm_loop

.wm_not_star:
        test al, al
        jne .wm_pat_not_end
        test bl, bl
        jz .wm_match
        jmp .wm_backtrack

.wm_pat_not_end:
        test bl, bl
        jz .wm_backtrack

        cmp al, '?'
        je .wm_consume
        cmp al, bl
        jne .wm_backtrack

.wm_consume:
        inc esi
        inc edi
        jmp .wm_loop

.wm_backtrack:
        mov edx, [wild_star_pat]
        test edx, edx
        jz .wm_fail

        mov edx, [wild_star_txt]
        cmp byte [edx], 0
        je .wm_fail
        inc edx
        mov [wild_star_txt], edx
        mov edi, edx
        mov esi, [wild_star_pat]
        inc esi
        jmp .wm_loop

.wm_match:
        stc
        jmp .wm_done

.wm_fail:
        clc

.wm_done:
        pop edx
        pop ebx
        pop eax
        ret

; Expand destination template with '*'
; ESI = template
; EDI = output buffer
; EDX = replacement text (usually matched source filename)
wildcard_expand_star:
        push eax
        push ebx
        push ecx
        push esi
        push edx
        xor ecx, ecx

.wes_loop:
        lodsb
        test al, al
        jz .wes_done
        cmp ecx, HBFS_MAX_FILENAME
        jge .wes_done
        cmp al, '*'
        jne .wes_copy_char

        ; splice replacement text
        mov ebx, edx
.wes_rep:
        mov al, [ebx]
        test al, al
        jz .wes_loop
        cmp ecx, HBFS_MAX_FILENAME
        jge .wes_done
        stosb
        inc ebx
        inc ecx
        jmp .wes_rep

.wes_copy_char:
        stosb
        inc ecx
        jmp .wes_loop

.wes_done:
        mov byte [edi], 0
        pop edx
        pop esi
        pop ecx
        pop ebx
        pop eax
        ret

; Compare two null-terminated strings at ESI and EDI
; Returns: ZF set if strings are equal
; Preserves: ESI, EDI
str_compare:
        push esi
        push edi
.sc_loop:
        mov al, [esi]
        cmp al, [edi]
        jne .sc_ne
        test al, al
        jz .sc_eq
        inc esi
        inc edi
        jmp .sc_loop
.sc_eq:
        pop edi
        pop esi
        xor eax, eax          ; ZF=1
        ret
.sc_ne:
        pop edi
        pop esi
        or eax, 1             ; ZF=0
        ret

; Check if string at ESI starts with string at EDI
; Returns: CF set if match, ESI advanced past match
str_starts_with:
        push esi
        push edi
.loop:
        mov al, [edi]
        test al, al
        jz .match               ; End of pattern = match

        cmp al, [esi]
        jne .no_match

        inc esi
        inc edi
        jmp .loop

.match:
        ; Check that next char is space or null (word boundary)
        mov al, [esi]
        cmp al, ' '
        je .yes
        cmp al, 0
        je .yes
        jmp .no_match

.yes:
        pop edi
        add esp, 4              ; Discard saved ESI
        ; Skip spaces after command
        call skip_spaces
        stc
        ret

.no_match:
        pop edi
        pop esi
        clc
        ret

; Parse hex byte from string at ESI
; Returns: AL = byte value, CF clear if valid byte, CF set if end of input
parse_hex_byte:
.skip:
        cmp byte [esi], ' '
        jne .start
        inc esi
        jmp .skip

.start:
        cmp byte [esi], 0
        je .end

        call .nibble
        jc .end                 ; No valid nibble found = end of input
        shl al, 4
        mov ah, al
        call .nibble
        jc .end_one             ; Only got high nibble
        or al, ah
        clc                     ; CF=0 = valid byte
        ret

.end_one:
        mov al, ah              ; Return just the high nibble
        clc                     ; CF=0 = valid byte
        ret

.end:
        stc                     ; CF=1 = no more data
        ret

; Read one hex nibble from [ESI]
; Returns: AL = 0-15, CF clear on success; CF set on end-of-string
.nibble:
        mov al, [esi]
        cmp al, 0
        je .nib_end
        inc esi

        cmp al, '0'
        jl .nib_skip
        cmp al, '9'
        jle .nib_digit
        cmp al, 'A'
        jl .nib_skip
        cmp al, 'F'
        jle .nib_upper
        cmp al, 'a'
        jl .nib_skip
        cmp al, 'f'
        jle .nib_lower
.nib_skip:
        jmp .nibble             ; Skip non-hex chars

.nib_digit:
        sub al, '0'
        clc                     ; CF=0 = success
        ret
.nib_upper:
        sub al, 'A' - 10
        clc
        ret
.nib_lower:
        sub al, 'a' - 10
        clc
        ret
.nib_end:
        stc                     ; CF=1 = end of string
        ret

;---------------------------------------
; Print system information at boot
;---------------------------------------
print_sysinfo:
        pushad
        call vga_set_info

        ; The CPU line is the processor's own answer, not a build-time claim:
        ; CPUID has already run, so the brand string and the family/model the
        ; machine reports are printed as they are.
        mov esi, msg_cpu
        call vga_print
        cmp dword [cpu_brand_len], 0
        je  .psi_cpu_unknown
        mov esi, cpu_brand
        call vga_print
        jmp .psi_cpu_details
.psi_cpu_unknown:
        mov esi, msg_cpu_unknown
        call vga_print
.psi_cpu_details:
        mov esi, msg_cpu_details
        call vga_print
        mov eax, [cpu_family]
        call vga_print_dec
        mov esi, msg_cpu_model
        call vga_print
        mov eax, [cpu_model]
        call vga_print_dec
        mov esi, msg_cpu_close
        call vga_print

        mov esi, msg_mem_detect
        call vga_print
        mov eax, [total_free_pages]
        shl eax, 2
        shr eax, 10
        call vga_print_dec
        mov esi, msg_mb
        call vga_print

        mov esi, msg_serial_info
        call vga_print

        call vga_reset_color
        popad
        ret

;=======================================================================
; SERIAL PORT (COM1) DRIVER
;=======================================================================

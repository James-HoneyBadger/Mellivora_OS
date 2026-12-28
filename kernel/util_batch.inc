cmd_exec_batch:
        pushad

        ; Guard against nested batch execution (shared buffers would corrupt)
        cmp byte [batch_running], 1
        jne .bat_not_nested
        call vga_set_error
        mov esi, msg_batch_nested
        call vga_print
        call vga_reset_color
        popad
        ret
.bat_not_nested:
        mov byte [batch_running], 1
        mov byte [shell_exit_flag], 0

        mov edi, batch_script_buf
        call hbfs_read_file
        jc .bat_nf
        ; Clamp script to buffer size
        cmp ecx, BATCH_BUFFER_SIZE - 1
        jle .bat_size_ok
        mov ecx, BATCH_BUFFER_SIZE - 1
.bat_size_ok:
        mov byte [batch_script_buf + ecx], 0
        mov esi, batch_script_buf
        call batch_run_loop
        popad
        ret
.bat_nf:
        mov byte [batch_running], 0
        call vga_set_error
        mov esi, msg_not_found
        call vga_print
        call vga_reset_color
        popad
        ret

;---------------------------------------
; batch_run_loop - Process batch script lines starting at ESI
; Called from cmd_exec_batch and shell_main (resume after external program)
; Input: ESI = current position in batch_script_buf
; On completion, clears batch_running flag
;---------------------------------------
batch_run_loop:
.brl_line:
        cmp byte [esi], 0
        je .brl_done
        mov edi, batch_line_buf
        xor ecx, ecx
.brl_cpln:
        lodsb
        cmp al, 0x0A
        je .brl_exec
        cmp al, 0x0D
        je .brl_cpln
        cmp al, 0
        je .brl_exec_last
        stosb
        inc ecx
        jmp .brl_cpln
.brl_exec_last:
        dec esi
.brl_exec:
        mov byte [edi], 0
        cmp ecx, 0
        je .brl_line
        ; --- Batch built-in directives ---
        ; 1. Skip label definitions (:LABEL) silently
        cmp byte [batch_line_buf], ':'
        je .brl_line

        ; 2. Skip REM comments (case-insensitive: rem<space> or rem<end>)
        mov al, [batch_line_buf]
        or al, 0x20
        cmp al, 'r'
        jne .brl_not_rem
        mov al, [batch_line_buf+1]
        or al, 0x20
        cmp al, 'e'
        jne .brl_not_rem
        mov al, [batch_line_buf+2]
        or al, 0x20
        cmp al, 'm'
        jne .brl_not_rem
        mov al, [batch_line_buf+3]
        cmp al, ' '
        je .brl_line
        cmp al, 0
        je .brl_line
.brl_not_rem:
        ; 3. v5.0: 'else' directive — if skip_else is set, skip to endif
        call batch_check_else
        jnc .brl_line           ; CF=0 = was an else

        ; 4. v5.0: 'endif' directive — clear if-block state
        call batch_check_endif
        jnc .brl_line           ; CF=0 = was an endif

        ; 5. goto directive
        call batch_check_goto
        jnc .brl_line           ; CF=0 = was a goto, ESI updated

        ; 6. if directive
        call batch_check_if
        jnc .brl_line           ; CF=0 = was an if, processed

        ; 7. v5.0: for directive
        call batch_check_for
        jnc .brl_line           ; CF=0 = was a for loop, processed

        ; 8. Check for @ prefix (silent execution)
        xor ebx, ebx            ; EBX = 0: echo
        cmp byte [batch_line_buf], '@'
        jne .brl_show_echo
        mov ebx, 1              ; EBX = 1: suppress echo
.brl_show_echo:
        ; Save resume position before executing (in case of external program)
        mov eax, esi
        sub eax, batch_script_buf
        mov [batch_resume_pos], eax
        push esi
        test ebx, ebx
        jnz .brl_skip_echo
        call vga_set_info
        mov esi, msg_batch_prefix
        call vga_print
        mov esi, batch_line_buf
        call vga_print
        mov al, 0x0A
        call vga_putchar
        call vga_reset_color
.brl_skip_echo:
        ; Copy batch_line_buf into line_buffer (skip @ prefix if present)
        mov esi, batch_line_buf
        cmp byte [esi], '@'
        jne .brl_do_copy
        inc esi
.brl_do_copy:
        mov edi, line_buffer
.brl_copy_loop:
        lodsb
        stosb
        test al, al
        jnz .brl_copy_loop
        call shell_parse_cmd
        pop esi
        cmp byte [shell_exit_flag], 0
        jne .brl_done
        jmp .brl_line
.brl_done:
        mov byte [batch_running], 0
        mov byte [shell_exit_flag], 0
        mov byte [batch_if_depth], 0
        mov byte [batch_skip_else], 0
        ret

;---------------------------------------
; batch_check_else - Handle 'else' block directive
; CF=0: was an else (ESI unchanged, but if skip_else set then skip to endif)
; CF=1: not an else
;---------------------------------------
batch_check_else:
        mov al, [batch_line_buf]
        or al, 0x20
        cmp al, 'e'
        jne .bce_not
        mov al, [batch_line_buf+1]
        or al, 0x20
        cmp al, 'l'
        jne .bce_not
        mov al, [batch_line_buf+2]
        or al, 0x20
        cmp al, 's'
        jne .bce_not
        mov al, [batch_line_buf+3]
        or al, 0x20
        cmp al, 'e'
        jne .bce_not
        mov al, [batch_line_buf+4]
        cmp al, ' '
        je .bce_have_cmd
        cmp al, 0
        jne .bce_not
        ; Bare 'else' — if skip_else is set, skip to endif
.bce_bare:
        cmp byte [batch_skip_else], 1
        jne .bce_done_clc       ; We're in the false-if branch, now execute the else block
        ; We're in the true-if branch, skip the else block
        call batch_skip_to_endif
.bce_done_clc:
        clc
        ret
.bce_have_cmd:
        ; 'else cmd' — run cmd only if skip_else is NOT set
        cmp byte [batch_skip_else], 1
        je .bce_done_clc        ; True branch was taken, skip this else command
        mov edi, batch_line_buf + 5     ; command after 'else '
        push esi
        mov esi, edi
        mov edi, line_buffer
.bce_cp:
        lodsb
        stosb
        test al, al
        jnz .bce_cp
        call shell_parse_cmd
        pop esi
        clc
        ret
.bce_not:
        stc
        ret

;---------------------------------------
; batch_check_endif - Handle 'endif' block directive
; CF=0: was an endif
; CF=1: not an endif
;---------------------------------------
batch_check_endif:
        mov al, [batch_line_buf]
        or al, 0x20
        cmp al, 'e'
        jne .bcef_not
        mov al, [batch_line_buf+1]
        or al, 0x20
        cmp al, 'n'
        jne .bcef_not
        mov al, [batch_line_buf+2]
        or al, 0x20
        cmp al, 'd'
        jne .bcef_not
        mov al, [batch_line_buf+3]
        or al, 0x20
        cmp al, 'i'
        jne .bcef_not
        mov al, [batch_line_buf+4]
        or al, 0x20
        cmp al, 'f'
        jne .bcef_not
        mov al, [batch_line_buf+5]
        cmp al, ' '
        je .bcef_done
        cmp al, 0
        jne .bcef_not
.bcef_done:
        ; Clear if-block state
        mov byte [batch_skip_else], 0
        clc
        ret
.bcef_not:
        stc
        ret

;---------------------------------------
; batch_skip_to_endif - Skip ESI forward to the next 'endif' at current depth
; Handles nested if/endif pairs.
; Clobbers: EAX, EBX, ECX, EDI
;---------------------------------------
batch_skip_to_endif:
        push esi
        xor ecx, ecx            ; nesting depth (extra ifs we need to skip over)

.bste_scan:
        ; Read next line into a local scan buffer
        cmp byte [esi], 0
        je .bste_eof
        ; Skip to next line start while peeking for if/endif
        mov edi, batch_line_buf ; reuse batch_line_buf for scanning
.bste_ln:
        lodsb
        cmp al, 0x0A
        je .bste_check
        cmp al, 0x0D
        je .bste_ln
        cmp al, 0
        je .bste_check_last
        mov [edi], al
        inc edi
        jmp .bste_ln
.bste_check_last:
        dec esi
.bste_check:
        mov byte [edi], 0
        ; Is this line an 'if '? If so, increment depth
        mov al, [batch_line_buf]
        or al, 0x20
        cmp al, 'i'
        jne .bste_try_endif
        mov al, [batch_line_buf+1]
        or al, 0x20
        cmp al, 'f'
        jne .bste_try_endif
        mov al, [batch_line_buf+2]
        cmp al, ' '
        jne .bste_try_endif
        inc ecx                 ; nested if
        jmp .bste_scan

.bste_try_endif:
        ; Is this line 'endif'?
        mov al, [batch_line_buf]
        or al, 0x20
        cmp al, 'e'
        jne .bste_scan
        mov al, [batch_line_buf+1]
        or al, 0x20
        cmp al, 'n'
        jne .bste_scan
        mov al, [batch_line_buf+2]
        or al, 0x20
        cmp al, 'd'
        jne .bste_scan
        mov al, [batch_line_buf+3]
        or al, 0x20
        cmp al, 'i'
        jne .bste_scan
        mov al, [batch_line_buf+4]
        or al, 0x20
        cmp al, 'f'
        jne .bste_scan
        ; Found 'endif'
        cmp ecx, 0
        je .bste_found
        dec ecx                 ; un-nest
        jmp .bste_scan

.bste_found:
        ; ESI now points past the endif line — good
        add esp, 4              ; discard saved ESI
        mov byte [batch_skip_else], 0
        ret

.bste_eof:
        pop esi                 ; restore original ESI on EOF
        ret

;---------------------------------------
; batch_check_for - Handle 'for %%x in (list) do cmd' directive
; CF=0: was a for loop, executed
; CF=1: not a for loop
;---------------------------------------
batch_check_for:
        ; Check for 'for ' prefix (case-insensitive)
        mov al, [batch_line_buf]
        or al, 0x20
        cmp al, 'f'
        jne .bcf_not
        mov al, [batch_line_buf+1]
        or al, 0x20
        cmp al, 'o'
        jne .bcf_not
        mov al, [batch_line_buf+2]
        or al, 0x20
        cmp al, 'r'
        jne .bcf_not
        cmp byte [batch_line_buf+3], ' '
        jne .bcf_not

        ; Parse: for %%VAR in (list) do cmd
        push esi
        mov esi, batch_line_buf + 4
        call skip_spaces

        ; Expect '%%' prefix for variable
        cmp byte [esi], '%'
        jne .bcf_fail_pop
        inc esi
        cmp byte [esi], '%'
        jne .bcf_fail_pop
        inc esi

        ; Get variable letter
        mov al, [esi]
        cmp al, 'a'
        jl .bcf_fail_pop
        cmp al, 'z'
        jg .bcf_fail_pop
        mov [batch_for_var], al
        mov byte [batch_for_var+1], 0
        inc esi
        call skip_spaces

        ; Expect 'in'
        mov al, [esi]
        or al, 0x20
        cmp al, 'i'
        jne .bcf_fail_pop
        inc esi
        mov al, [esi]
        or al, 0x20
        cmp al, 'n'
        jne .bcf_fail_pop
        inc esi
        call skip_spaces

        ; Expect '('
        cmp byte [esi], '('
        jne .bcf_fail_pop
        inc esi
        call skip_spaces

        ; Remember start of list
        push esi                ; PUSH: list start

        ; Find 'do' keyword (to get command template)
        ; Scan to ')' to find end of list, then skip to 'do'
.bcf_find_close:
        cmp byte [esi], 0
        je .bcf_fail_list
        cmp byte [esi], ')'
        je .bcf_found_close
        inc esi
        jmp .bcf_find_close
.bcf_found_close:
        mov byte [esi], 0       ; null-terminate list (temp)
        push esi                ; PUSH: ')' position
        inc esi
        call skip_spaces

        ; Expect 'do'
        mov al, [esi]
        or al, 0x20
        cmp al, 'd'
        jne .bcf_fail_paren
        inc esi
        mov al, [esi]
        or al, 0x20
        cmp al, 'o'
        jne .bcf_fail_paren
        inc esi
        cmp byte [esi], ' '
        jne .bcf_fail_paren
        call skip_spaces

        ; ESI now points to command template (after 'do ')
        ; Save command template to for_cmd_buf
        mov edi, for_cmd_buf
        xor ecx, ecx
.bcf_cp_cmd:
        lodsb
        stosb
        test al, al
        jz .bcf_cmd_done
        inc ecx
        jmp .bcf_cp_cmd
.bcf_cmd_done:

        ; Restore ')' position and re-null-terminate
        pop esi                 ; POP: ')' position
        mov byte [esi], ')'     ; restore ')'

        ; Restore list start
        pop esi                 ; POP: list start

        ; Iterate over the list
.bcf_iter:
        call skip_spaces
        cmp byte [esi], ')'
        je .bcf_iter_done
        cmp byte [esi], 0
        je .bcf_iter_done

        ; Extract one list item to batch_for_val
        mov edi, batch_for_val
        xor ecx, ecx
.bcf_item:
        mov al, [esi]
        cmp al, 0
        je .bcf_item_end
        cmp al, ')'
        je .bcf_item_end
        cmp al, ' '
        je .bcf_item_end
        stosb
        inc esi
        inc ecx
        cmp ecx, 255
        jb .bcf_item
.bcf_item_end:
        mov byte [edi], 0

        ; Expand for_cmd_buf with %%VAR substitution into line_buffer
        ; Simple: replace occurrences of "%%X" with batch_for_val
        mov esi, for_cmd_buf
        mov edi, line_buffer
        movzx ebx, byte [batch_for_var]  ; the variable letter

.bcf_expand:
        lodsb
        cmp al, 0
        je .bcf_expand_done
        cmp al, '%'
        jne .bcf_novar
        cmp byte [esi], '%'
        jne .bcf_novar
        ; Check if next char is our variable letter
        mov ah, [esi+1]
        or ah, 0x20
        cmp ah, bl
        je .bcf_subst
        ; It's a %% but not our variable — output %%
        stosb
        lodsb                   ; consume second %
        stosb
        lodsb                   ; consume var letter
        stosb
        jmp .bcf_expand
.bcf_subst:
        add esi, 2              ; skip second '%' and variable letter
        ; Copy batch_for_val into output
        push esi
        mov esi, batch_for_val
.bcf_val_cp:
        lodsb
        test al, al
        jz .bcf_val_done
        stosb
        jmp .bcf_val_cp
.bcf_val_done:
        pop esi
        jmp .bcf_expand
.bcf_novar:
        stosb
        jmp .bcf_expand
.bcf_expand_done:
        mov byte [edi], 0

        ; Execute the expanded command
        push esi
        call shell_parse_cmd
        pop esi
        jmp .bcf_iter

.bcf_iter_done:
        pop esi                 ; restore outer batch ESI
        clc
        ret

.bcf_fail_list:
.bcf_fail_paren:
        pop esi                 ; list start
        pop esi                 ; outer batch ESI
        clc                     ; still "consumed" — was syntactically a for
        ret

.bcf_fail_pop:
        pop esi                 ; outer batch ESI
.bcf_not:
        stc
        ret

;---------------------------------------
; batch_check_goto - Handle 'goto LABEL' batch directive
; Input: batch_line_buf = current line, ESI = next-line ptr (batch loop pos)
; Output: CF=0: was a goto, ESI updated; CF=1: not a goto
; Clobbers: EAX, EBX, ECX, EDX, EDI
;---------------------------------------
batch_check_goto:
        mov al, [batch_line_buf]
        or al, 0x20
        cmp al, 'g'
        jne .bcg_not
        mov al, [batch_line_buf+1]
        or al, 0x20
        cmp al, 'o'
        jne .bcg_not
        mov al, [batch_line_buf+2]
        or al, 0x20
        cmp al, 't'
        jne .bcg_not
        mov al, [batch_line_buf+3]
        or al, 0x20
        cmp al, 'o'
        jne .bcg_not
        mov al, [batch_line_buf+4]
        cmp al, ' '
        je .bcg_have_label
        cmp al, 0
        jne .bcg_not            ; 'goto' prefix of longer word
        ; Bare 'goto' with no label: advance ESI to end of script
        mov esi, batch_script_buf
.bcg_eof_scan:
        cmp byte [esi], 0
        je .bcg_done_clc
        inc esi
        jmp .bcg_eof_scan
.bcg_have_label:
        mov ebx, batch_line_buf + 5     ; EBX = label name pointer
.bcg_sp:
        cmp byte [ebx], ' '
        jne .bcg_got_label
        inc ebx
        jmp .bcg_sp
.bcg_got_label:
        push esi                        ; save batch loop position
        mov edi, ebx                    ; EDI = label name for batch_find_label
        call batch_find_label           ; modifies ESI if found (CF=0)
        jnc .bcg_found
        ; Label not found
        pop esi                         ; restore batch loop position
        call vga_set_error
        push esi
        mov esi, msg_batch_label_nf
        call vga_print
        mov esi, ebx                    ; label name
        call vga_print
        mov al, 0x0A
        call vga_putchar
        pop esi
        call vga_reset_color
        ; Advance ESI to end of script to abort
        mov esi, batch_script_buf
.bcg_abort_scan:
        cmp byte [esi], 0
        je .bcg_done_clc
        inc esi
        jmp .bcg_abort_scan
.bcg_found:
        mov eax, esi            ; EAX = new position from batch_find_label
        pop esi                 ; discard saved old position
        mov esi, eax            ; set new position
.bcg_done_clc:
        clc
        ret
.bcg_not:
        stc
        ret

;---------------------------------------
; batch_find_label - Find ':LABEL' in batch_script_buf
; Input: EDI = null-terminated label name (without ':')
; Output: CF=0: ESI = ptr to first char of line after ':LABEL' line
;         CF=1: not found, EDI restored, ESI trashed
; Clobbers: EAX, EBX (preserves ECX, EDX, EDI)
;---------------------------------------
batch_find_label:
        push edx
        mov edx, edi            ; EDX = label name (preserve EDI via EDX)
        mov esi, batch_script_buf
.bfl_outer:
        cmp byte [esi], 0
        je .bfl_nf
        cmp byte [esi], ':'
        je .bfl_try_match
        ; Not ':', skip to end of line
.bfl_skip_line:
        lodsb
        cmp al, 0
        je .bfl_at_end
        cmp al, 0x0A
        jne .bfl_skip_line
        jmp .bfl_outer
.bfl_at_end:
        dec esi
        jmp .bfl_nf
.bfl_try_match:
        inc esi                 ; skip ':'
        mov edi, edx            ; EDI = label name
.bfl_cmp:
        mov al, [esi]
        mov bl, [edi]
        or al, 0x20
        or bl, 0x20
        cmp bl, 0
        je .bfl_end_check       ; label name exhausted
        cmp al, bl
        jne .bfl_no_match
        inc esi
        inc edi
        jmp .bfl_cmp
.bfl_end_check:
        ; Label name matched - check ESI is at word boundary
        mov al, [esi]
        cmp al, 0
        je .bfl_matched
        cmp al, 0x0A
        je .bfl_matched
        cmp al, 0x0D
        je .bfl_matched
        cmp al, ' '
        je .bfl_matched
.bfl_no_match:
        ; Not a match - skip rest of line
        mov al, [esi]
        cmp al, 0
        je .bfl_nf
        inc esi
        cmp al, 0x0A
        jne .bfl_no_match
        jmp .bfl_outer
.bfl_matched:
        ; Skip to end of ':LABEL' line so ESI points to next line
.bfl_skip_rest:
        lodsb
        cmp al, 0
        je .bfl_found
        cmp al, 0x0A
        jne .bfl_skip_rest
.bfl_found:
        mov edi, edx            ; restore EDI
        pop edx
        clc
        ret
.bfl_nf:
        mov edi, edx            ; restore EDI
        pop edx
        stc
        ret

;---------------------------------------
; batch_check_if - Handle 'if [not] errorlevel N cmd' batch directive
; Input: batch_line_buf = current line, ESI = batch loop position
; Output: CF=0: was an if, ESI possibly updated (if cmd was goto)
;         CF=1: not an if, ESI unchanged
; Clobbers: EAX, EBX, ECX, EDX, EDI
;---------------------------------------
batch_check_if:
        ; `if COND; then ...; fi` is the shell's form: leave it to the
        ; dispatcher instead of treating it as a batch conditional.
        push esi
        mov esi, batch_line_buf
.bci_scan:
        mov al, [esi]
        test al, al
        jz .bci_scan_plain
        cmp al, ';'
        jne .bci_scan_next
        inc esi
.bci_scan_sp:
        cmp byte [esi], ' '
        jne .bci_scan_kw
        inc esi
        jmp .bci_scan_sp
.bci_scan_kw:
        cmp byte [esi], 't'
        jne .bci_scan_next
        cmp byte [esi + 1], 'h'
        jne .bci_scan_next
        cmp byte [esi + 2], 'e'
        jne .bci_scan_next
        cmp byte [esi + 3], 'n'
        jne .bci_scan_next
        pop esi
        stc                     ; not a batch conditional
        ret
.bci_scan_next:
        inc esi
        jmp .bci_scan
.bci_scan_plain:
        pop esi

        mov al, [batch_line_buf]
        or al, 0x20
        cmp al, 'i'
        jne .bci_not
        mov al, [batch_line_buf+1]
        or al, 0x20
        cmp al, 'f'
        jne .bci_not
        cmp byte [batch_line_buf+2], ' '
        jne .bci_not
        ; It's an 'if' - save batch loop ESI
        push esi                ; PUSH#1: batch loop ESI
        ; EDI walks through the condition starting at batch_line_buf+3
        mov edi, batch_line_buf + 3
        ; Skip leading spaces
.bci_sp1:
        cmp byte [edi], ' '
        jne .bci_sp1_done
        inc edi
        jmp .bci_sp1
.bci_sp1_done:
        ; Check for 'not ' keyword
        xor ebx, ebx            ; EBX = 0: normal (not inverted)
        mov al, [edi]
        or al, 0x20
        cmp al, 'n'
        jne .bci_no_not
        mov al, [edi+1]
        or al, 0x20
        cmp al, 'o'
        jne .bci_no_not
        mov al, [edi+2]
        or al, 0x20
        cmp al, 't'
        jne .bci_no_not
        cmp byte [edi+3], ' '
        jne .bci_no_not
        mov ebx, 1              ; invert condition
        add edi, 4
.bci_sp2:
        cmp byte [edi], ' '
        jne .bci_no_not
        inc edi
        jmp .bci_sp2
.bci_no_not:
        ; Check for 'exist ' keyword (case-insensitive)
        push edi                ; save condition start
        mov al, [edi]
        or al, 0x20
        cmp al, 'e'
        jne .bci_try_str
        mov al, [edi+1]
        or al, 0x20
        cmp al, 'x'
        jne .bci_try_str
        mov al, [edi+2]
        or al, 0x20
        cmp al, 'i'
        jne .bci_try_str
        mov al, [edi+3]
        or al, 0x20
        cmp al, 's'
        jne .bci_try_str
        mov al, [edi+4]
        or al, 0x20
        cmp al, 't'
        jne .bci_try_str
        cmp byte [edi+5], ' '
        jne .bci_try_str
        ; 'exist FILENAME'
        add esp, 4              ; discard EDI save
        add edi, 6
.bci_exist_sp:
        cmp byte [edi], ' '
        jne .bci_exist_fname
        inc edi
        jmp .bci_exist_sp
.bci_exist_fname:
        ; Copy filename to filename_buf
        push edi
        mov esi, edi
        mov edi, filename_buf
.bci_exist_cp:
        lodsb
        cmp al, 0
        je .bci_exist_end
        cmp al, ' '
        je .bci_exist_end
        stosb
        jmp .bci_exist_cp
.bci_exist_end:
        mov byte [edi], 0
        pop edi                 ; EDI = original filename start in batch_line_buf
        ; EDI now points past the filename — find command part
.bci_exist_skip:
        mov al, [edi]
        cmp al, 0
        je .bci_exist_eval
        cmp al, ' '
        je .bci_exist_sp2
        inc edi
        jmp .bci_exist_skip
.bci_exist_sp2:
        inc edi
        cmp byte [edi], ' '
        je .bci_exist_sp2
.bci_exist_eval:
        ; EDI = command after filename (or end of line for block-if)
        push edi                ; save command pointer
        ; Check if file exists
        mov esi, filename_buf
        call hbfs_load_root_dir
        call hbfs_find_file
        ; CF=1 means not found
        pushf
        pop eax
        and eax, 1              ; EAX = 1 if not found (CF set = file absent)
        ; condition_met = !CF XOR invert = !file_absent XOR invert
        ; file_present = (CF=0), so condition = (1-EAX) XOR EBX
        ; if EBX=0 (no 'not'): condition = (EAX == 0) i.e. file exists
        ; if EBX=1 ('not'):    condition = (EAX == 1) i.e. file absent
        xor eax, ebx            ; EAX = 0: condition not met; 1: met (with inversion)
        ; But we need: met = file_present XOR EBX
        ; file_present = (CF==0) = (EAX_before==0), so met = (1-EAX_cf) XOR EBX
        ; We set EAX=CF(1=absent), so met = (1-EAX) XOR EBX
        ; XOR gives: 1-EAX XOR EBX
        ; Recalculate properly:
        ; EAX here = CF XOR EBX (after our xor).  met = (CF==0) XOR EBX = !CF XOR EBX
        ; !CF = 1-CF; !CF XOR EBX.  We have EAX = CF XOR EBX.
        ; !CF XOR EBX = 1 XOR CF XOR EBX = 1 XOR EAX. So:
        xor eax, 1              ; EAX = 1 means condition met
        pop edi                 ; restore command pointer
        pop esi                 ; restore batch loop ESI (PUSH#1)
        test eax, eax
        jz .bci_exist_not_met   ; condition not met
        ; Condition met — execute command at EDI (or set skip_else for block-if)
        cmp byte [edi], 0
        jne .bci_exist_run_cmd
        mov byte [batch_skip_else], 1
        jmp .bci_done_clc
.bci_exist_run_cmd:
        push esi
        mov esi, edi
        mov edi, line_buffer
.bci_exist_run:
        lodsb
        stosb
        test al, al
        jnz .bci_exist_run
        call shell_parse_cmd
        pop esi
        jmp .bci_done_clc
.bci_exist_not_met:
        cmp byte [edi], 0
        je .bci_exist_skip_blk
        jmp .bci_done_clc       ; inline single-line skip — nothing to execute
.bci_exist_skip_blk:
        call batch_skip_to_endif
        jmp .bci_done_clc

.bci_try_str:
        pop edi                 ; restore condition start
        ; Check for '"str1"=="str2"' string comparison
        cmp byte [edi], '"'
        jne .bci_try_errorlevel
        ; Parse: "STR1"=="STR2" cmd
        push edi                ; save EDI for fallback
        inc edi
        ; Copy STR1
        mov esi, batch_cmp_str1
.bci_str1:
        mov al, [edi]
        cmp al, '"'
        je .bci_str1_done
        cmp al, 0
        je .bci_str_fail
        mov [esi], al
        inc esi
        inc edi
        jmp .bci_str1
.bci_str1_done:
        mov byte [esi], 0
        inc edi                 ; skip closing '"'
        ; Expect '=='
        cmp byte [edi], '='
        jne .bci_str_fail
        inc edi
        cmp byte [edi], '='
        jne .bci_str_fail
        inc edi
        ; Expect opening '"'
        cmp byte [edi], '"'
        jne .bci_str_fail
        inc edi
        ; Copy STR2
        mov esi, batch_cmp_str2
.bci_str2:
        mov al, [edi]
        cmp al, '"'
        je .bci_str2_done
        cmp al, 0
        je .bci_str_fail
        mov [esi], al
        inc esi
        inc edi
        jmp .bci_str2
.bci_str2_done:
        mov byte [esi], 0
        inc edi                 ; skip closing '"'
        ; Skip spaces before command
.bci_str_skip_sp:
        cmp byte [edi], ' '
        jne .bci_str_cmp
        inc edi
        jmp .bci_str_skip_sp
.bci_str_cmp:
        add esp, 4              ; discard saved EDI
        ; Compare STR1 and STR2
        push edi                ; save command pointer
        mov esi, batch_cmp_str1
        mov edi, batch_cmp_str2
.bci_strcmp:
        mov al, [esi]
        mov cl, [edi]
        cmp al, cl
        jne .bci_str_neq
        inc esi
        inc edi
        test al, al
        jnz .bci_strcmp
        ; Equal
        pop edi                 ; restore command pointer
        pop esi                 ; restore batch loop ESI
        ; condition: equal XOR invert
        test ebx, ebx           ; EBX=0: equal is true; EBX=1: equal is false (not eq)
        jnz .bci_str_eq_skip    ; EBX=1 and equal: condition false
        ; Execute command
        cmp byte [edi], 0
        jne .bci_str_eq_cmd
        mov byte [batch_skip_else], 1   ; block-if, condition true
        jmp .bci_done_clc
.bci_str_eq_cmd:
        push esi
        mov esi, edi
        mov edi, line_buffer
.bci_str_run:
        lodsb
        stosb
        test al, al
        jnz .bci_str_run
        call shell_parse_cmd
        pop esi
        jmp .bci_done_clc
.bci_str_eq_skip:
        cmp byte [edi], 0
        je .bci_str_eq_blk_skip
        jmp .bci_done_clc
.bci_str_eq_blk_skip:
        call batch_skip_to_endif
        jmp .bci_done_clc
.bci_str_neq:
        ; Not equal
        pop edi                 ; restore command pointer
        pop esi                 ; restore batch loop ESI
        test ebx, ebx           ; EBX=0: equal expected, not met; EBX=1: not-equal = met
        jz .bci_str_neq_skip
        ; Condition met
        cmp byte [edi], 0
        jne .bci_str_neq_cmd
        mov byte [batch_skip_else], 1   ; block-if, condition true
        jmp .bci_done_clc
.bci_str_neq_cmd:
        push esi
        mov esi, edi
        mov edi, line_buffer
.bci_strnq_run:
        lodsb
        stosb
        test al, al
        jnz .bci_strnq_run
        call shell_parse_cmd
        pop esi
        jmp .bci_done_clc
.bci_str_neq_skip:
        cmp byte [edi], 0
        je .bci_str_neq_blk
        jmp .bci_done_clc
.bci_str_neq_blk:
        call batch_skip_to_endif
        jmp .bci_done_clc
.bci_str_fail:
        pop edi                 ; discard saved EDI
        ; Fall through to errorlevel check (treat as unrecognised)
        jmp .bci_el_fail

.bci_try_errorlevel:
        ; Check for 'errorlevel ' keyword (case-insensitive)
        push edi                ; PUSH#2: saved EDI before keyword check
        push esi                ; PUSH#3: saved ESI (= batch loop ESI currently)
        mov esi, msg_if_el_kw   ; "errorlevel "
.bci_el_cmp:
        mov al, [esi]
        cmp al, 0
        je .bci_el_match        ; keyword exhausted = matched
        mov cl, [edi]
        or cl, 0x20
        cmp al, cl
        jne .bci_el_fail
        inc esi
        inc edi
        jmp .bci_el_cmp
.bci_el_match:
        pop esi                 ; discard PUSH#3 (keyword traversal ESI)
        add esp, 4              ; discard PUSH#2 (saved EDI)
        ; Stack: PUSH#1 only; EDI points to digit string for N
        xor edx, edx
.bci_getdig:
        mov al, [edi]
        cmp al, '0'
        jb .bci_n_done
        cmp al, '9'
        ja .bci_n_done
        sub al, '0'
        imul edx, 10
        movzx eax, al
        add edx, eax
        inc edi
        jmp .bci_getdig
.bci_n_done:
        cmp byte [edi], ' '
        jne .bci_check
        inc edi
.bci_check:
        ; EDI = command to run; EDX = N; EBX = invert flag
        mov eax, [shell_last_status]
        cmp eax, edx
        jb .bci_below           ; status < N
        ; status >= N: condition true unless inverted
        test ebx, ebx
        jnz .bci_skip
        jmp .bci_execute
.bci_below:
        ; status < N: condition true if inverted
        test ebx, ebx
        jz .bci_skip
.bci_execute:
        ; Check if command is 'goto LABEL'
        mov al, [edi]
        or al, 0x20
        cmp al, 'g'
        jne .bci_run_cmd
        mov al, [edi+1]
        or al, 0x20
        cmp al, 'o'
        jne .bci_run_cmd
        mov al, [edi+2]
        or al, 0x20
        cmp al, 't'
        jne .bci_run_cmd
        mov al, [edi+3]
        or al, 0x20
        cmp al, 'o'
        jne .bci_run_cmd
        cmp byte [edi+4], ' '
        jne .bci_run_cmd
        ; It's 'goto LABEL'
        add edi, 5
.bci_goto_sp:
        cmp byte [edi], ' '
        jne .bci_do_goto
        inc edi
        jmp .bci_goto_sp
.bci_do_goto:
        call batch_find_label   ; EDI = label name; sets ESI if found
        jnc .bci_goto_found
        ; Label not found
        call vga_set_error
        mov esi, msg_batch_label_nf
        call vga_print
        mov esi, edi            ; label name (EDI preserved by batch_find_label)
        call vga_print
        mov al, 0x0A
        call vga_putchar
        call vga_reset_color
        pop esi                 ; restore batch loop ESI (PUSH#1)
        ; Abort: advance to end of script
        mov esi, batch_script_buf
.bci_if_abort:
        cmp byte [esi], 0
        je .bci_done_clc
        inc esi
        jmp .bci_if_abort
.bci_goto_found:
        ; ESI = new batch position (set by batch_find_label)
        mov eax, esi
        pop esi                 ; pop saved batch loop ESI (PUSH#1)
        mov esi, eax            ; set to new position
        jmp .bci_done_clc
.bci_run_cmd:
        ; Copy EDI (command) to line_buffer and execute
        cmp byte [edi], 0
        jne .bci_inline_cmd
        ; Block-if: condition true, mark so that when else is reached we skip it
        mov byte [batch_skip_else], 1
        pop esi                 ; restore PUSH#1 batch loop ESI
        jmp .bci_done_clc
.bci_inline_cmd:
        push esi                ; PUSH#2: save ESI around shell_parse_cmd
        mov esi, edi
        mov edi, line_buffer
.bci_cp:
        lodsb
        stosb
        test al, al
        jnz .bci_cp
        call shell_parse_cmd
        pop esi                 ; restore PUSH#2 inner ESI
        pop esi                 ; restore PUSH#1 batch loop ESI
        jmp .bci_done_clc
.bci_skip:
        ; Condition not met
        pop esi                 ; restore PUSH#1 batch loop ESI
        ; If the if had no inline command it was a block-if; skip to else/endif
        cmp byte [edi], 0
        je .bci_skip_block
        jmp .bci_done_clc
.bci_skip_block:
        ; Block-if condition failed: scan forward to else/endif
        call batch_skip_to_endif
        jmp .bci_done_clc
.bci_el_fail:
        ; Unrecognized condition keyword
        pop esi                 ; discard PUSH#3
        pop edi                 ; restore PUSH#2 (EDI before keyword check)
        pop esi                 ; restore PUSH#1 batch loop ESI
.bci_done_clc:
        clc
        ret
.bci_not:
        stc
        ret

; Skip leading flag words in a command tail.
; parse_flags() records the flags but restores its input pointer, so a command
; that also takes an argument has to step over the flags itself.
;   In : ESI = command tail (may start with spaces and "-x" words)
;   Out: ESI = first non-flag word, or the terminating NUL

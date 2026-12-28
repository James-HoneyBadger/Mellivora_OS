; Raw SYS_GETARGS tail tokenizer: ESI cursor -> EAX token or 0 at end.
; CF=1 for unmatched quotes. Compacts each token in place, preserves other
; registers, recognizes spaces/tabs and paired single/double quotes.
; No backslash escape processing (the shell owns that policy).
mv_next_arg:
        push ebx
        push edx
        push edi
.skip:
        mov al, [esi]
        test al, al
        jz .none
        cmp al, ' '
        je .skip_one
        cmp al, 9
        jne .found
.skip_one:
        inc esi
        jmp .skip
.found:
        mov edx, esi
        mov edi, esi
        xor ebx, ebx
.scan:
        mov al, [esi]
        test al, al
        jz .end
        inc esi
        test bl, bl
        jnz .quoted
        cmp al, ' '
        je .finish
        cmp al, 9
        je .finish
        cmp al, 39
        je .quote
        cmp al, 34
        je .quote
        jmp .copy
.quote:
        mov bl, al
        jmp .scan
.quoted:
        cmp al, bl
        jne .copy
        xor bl, bl
        jmp .scan
.copy:
        mov [edi], al
        inc edi
        jmp .scan
.end:
        test bl, bl
        jnz .bad
.finish:
        mov byte [edi], 0
        mov eax, edx
        clc
        jmp .return
.none:
        xor eax, eax
        clc
        jmp .return
.bad:
        xor eax, eax
        stc
.return:
        pop edi
        pop edx
        pop ebx
        ret

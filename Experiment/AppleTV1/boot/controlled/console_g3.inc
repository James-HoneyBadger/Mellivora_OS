; SPDX-License-Identifier: GPL-3.0-only
; G3 HDMI text console. Geometry derives only from the validated aperture.
; The top eight scanlines preserve the kernel-entry marker.
atv1_screen_reset:
        pushad
        mov eax, 2
        cmp dword [BOOTINFO_BASE+0x38], 1000
        jb .scale_ok
        cmp dword [BOOTINFO_BASE+0x3C], 600
        jb .scale_ok
        inc eax
        cmp dword [BOOTINFO_BASE+0x38], 1600
        jb .scale_ok
        cmp dword [BOOTINFO_BASE+0x3C], 900
        jb .scale_ok
        inc eax
.scale_ok:
        mov [atv1_scale], eax
        imul ebx, eax, 6
        mov [atv1_cellw], ebx
        imul eax, 8
        mov [atv1_cellh], eax
        mov eax, [BOOTINFO_BASE+0x38]
        sub eax, 32                  ; 16 px side margins
        xor edx, edx
        div ebx
        mov [atv1_cols], eax
        imul eax, ebx
        mov [atv1_textwidth], eax
        mov eax, [BOOTINFO_BASE+0x3C]
        sub eax, 32                  ; top 24, bottom at least 8
        xor edx, edx
        div dword [atv1_cellh]
        mov [atv1_rows], eax
        mov edi, [BOOTINFO_BASE+0x30]
        mov ebx, [BOOTINFO_BASE+0x34]
        lea edi, [edi+ebx*8]
        mov edx, [BOOTINFO_BASE+0x3C]
        sub edx, 8
        mov eax, 0x00101D29
        mov esi, [BOOTINFO_BASE+0x38]
        shl esi, 2
        sub ebx, esi
.clear:
        mov ecx, [BOOTINFO_BASE+0x38]
        rep stosd
        add edi, ebx
        dec edx
        jnz .clear
        mov dword [atv1_col], 0
        mov dword [atv1_row], 0
        popad
        ret

atv1_putchar:
        pushad
        mov ebx, [ATV_LOG_LEN]
        cmp ebx, 8191
        jae .logged
        mov [atv1_log+ebx], al
        inc dword [ATV_LOG_LEN]
.logged:
        cmp al, 8
        je .backspace
        cmp al, 13
        je .cr
        cmp al, 10
        je .nl
        cmp al, 9
        je .tab
        cmp al, 32
        jb .out
        movzx ebp, al
        ; Delayed wrap: exact-width line followed by LF advances once.
        mov eax, [atv1_col]
        cmp eax, [atv1_cols]
        jb .print
        call atv1_next_line
.print:
        call atv1_draw_cell
        inc dword [atv1_col]
        jmp .out
.backspace:
        cmp dword [atv1_col], 0
        jne .erase
        cmp dword [atv1_row], 0
        je .out
        dec dword [atv1_row]
        mov eax, [atv1_cols]
        mov [atv1_col], eax
.erase:
        dec dword [atv1_col]
        mov ebp, ' '
        call atv1_draw_cell
        jmp .out
.tab:
        mov ebp, ' '
        mov eax, [atv1_col]
        cmp eax, [atv1_cols]
        jb .tab_draw
        call atv1_next_line
.tab_draw:
        call atv1_draw_cell
        inc dword [atv1_col]
        mov eax, [atv1_col]
        cmp eax, [atv1_cols]
        jae .out
        test eax, 3
        jnz .tab_draw
        jmp .out
.nl:
        call atv1_next_line
        jmp .out
.cr:
        mov dword [atv1_col], 0
.out:
        popad
        ret

; EBP is a character; all registers are retained for the caller.
atv1_draw_cell:
        pushad
        mov eax, [atv1_row]
        imul eax, [atv1_cellh]
        add eax, 24
        imul eax, [BOOTINFO_BASE+0x34]
        mov edi, [BOOTINFO_BASE+0x30]
        add edi, eax
        mov eax, [atv1_col]
        imul eax, [atv1_cellw]
        lea edi, [edi+eax*4+64]
        mov esi, atv1_glyph_question
        cmp ebp, ' '
        jne .digits
        mov esi, atv1_glyph_blank
        jmp .glyph
.digits:
        cmp ebp, '0'
        jb .punct
        cmp ebp, '9'
        jbe .digit
        cmp ebp, 'A'
        jb .punct
        cmp ebp, 'Z'
        jbe .upper
        cmp ebp, 'a'
        jb .punct
        cmp ebp, 'z'
        ja .punct
        sub ebp, 'a'
        imul ebp, 7
        lea esi, [atv1_lowercase+ebp]
        jmp .glyph
.upper:
        sub ebp, 'A'-10
        jmp .index
.digit:
        sub ebp, '0'
.index:
        imul ebp, 7
        lea esi, [atv1_glyph_table+ebp]
        jmp .glyph
.punct:
        xor edx, edx
.search:
        cmp edx, atv1_punctuation_end-atv1_punctuation
        jae .extra
        mov eax, ebp
        cmp al, [atv1_punctuation+edx]
        je .found
        inc edx
        jmp .search
.found:
        imul edx, 7
        lea esi, [atv1_punctuation_glyphs+edx]
        jmp .glyph
.extra:
        xor edx, edx
.extra_search:
        cmp edx, atv1_extra_end-atv1_extra
        jae .glyph
        mov eax, ebp
        cmp al, [atv1_extra+edx]
        je .extra_found
        inc edx
        jmp .extra_search
.extra_found:
        imul edx, 7
        lea esi, [atv1_extra_glyphs+edx]
.glyph:
        xor ebp, ebp                 ; glyph row, then blank eighth row
.scan:
        mov edx, [atv1_scale]
.repeat_scan:
        xor ebx, ebx
        cmp ebp, 7
        jae .bits
        movzx ebx, byte [esi+ebp]
.bits:
        shl ebx, 1                  ; bit 5 first, sixth column blank
        push edx
        mov edx, 6
.pixel:
        mov eax, 0x00101D29
        test ebx, 32
        jz .paint
        mov eax, 0x00E7F4F1
.paint:
        mov ecx, [atv1_scale]
        rep stosd
        shl ebx, 1
        dec edx
        jnz .pixel
        pop edx
        add edi, [BOOTINFO_BASE+0x34]
        mov eax, [atv1_cellw]
        shl eax, 2
        sub edi, eax
        dec edx
        jnz .repeat_scan
        inc ebp
        cmp ebp, 8
        jb .scan
        popad
        ret

atv1_next_line:
        pushad
        mov dword [atv1_col], 0
        inc dword [atv1_row]
        mov eax, [atv1_rows]
        cmp [atv1_row], eax
        jb .done
        dec eax
        mov [atv1_row], eax
        imul eax, [atv1_cellh]
        mov edx, eax                 ; scanlines to copy
        mov ebx, [BOOTINFO_BASE+0x34]
        mov edi, [BOOTINFO_BASE+0x30]
        imul eax, ebx, 24
        lea edi, [edi+eax+64]
        mov esi, edi
        mov eax, [atv1_cellh]
        imul eax, ebx
        add esi, eax
        mov eax, [atv1_textwidth]
        shl eax, 2
        sub ebx, eax                 ; pitch minus text rectangle
        test edx, edx
        jz .blank
.scroll:
        mov ecx, [atv1_textwidth]
        rep movsd
        add esi, ebx
        add edi, ebx
        dec edx
        jnz .scroll
.blank:
        mov edx, [atv1_cellh]
        mov eax, 0x00101D29
.blank_scan:
        mov ecx, [atv1_textwidth]
        rep stosd
        add edi, ebx
        dec edx
        jnz .blank_scan
.done:
        popad
        ret

atv1_scale: dd 0
atv1_cellw: dd 0
atv1_cellh: dd 0
atv1_cols: dd 0
atv1_rows: dd 0
atv1_textwidth: dd 0
; Original matching 5x7 low-case glyphs; no external font dependency.
atv1_lowercase:
 db 0,0,14,1,15,17,15
 db 16,16,22,25,17,17,30
 db 0,0,14,16,16,17,14
 db 1,1,13,19,17,17,15
 db 0,0,14,17,31,16,14
 db 6,9,8,28,8,8,8
 db 0,0,15,17,15,1,14
 db 16,16,22,25,17,17,17
 db 4,0,12,4,4,4,14
 db 2,0,6,2,2,18,12
 db 16,16,18,20,24,20,18
 db 12,4,4,4,4,4,14
 db 0,0,26,21,21,21,21
 db 0,0,22,25,17,17,17
 db 0,0,14,17,17,17,14
 db 0,0,30,17,30,16,16
 db 0,0,15,17,15,1,1
 db 0,0,22,25,16,16,16
 db 0,0,15,16,14,1,30
 db 8,8,28,8,8,9,6
 db 0,0,17,17,17,19,13
 db 0,0,17,17,17,10,4
 db 0,0,17,17,21,21,10
 db 0,0,17,10,4,10,17
 db 0,0,17,17,15,1,14
 db 0,0,31,2,4,8,31
atv1_extra: db '|','<','?','"','#','$','%','&',92,';','@','^',96,'{','}','~'
atv1_extra_end:
atv1_extra_glyphs:
 db 4,4,4,4,4,4,4
 db 1,2,4,8,4,2,1
 db 14,17,1,2,4,0,4
 db 10,10,0,0,0,0,0
 db 10,10,31,10,31,10,10
 db 4,15,20,14,5,30,4
 db 17,2,4,8,16,17,0
 db 12,18,20,8,21,18,13
 db 16,16,8,4,2,1,1
 db 0,4,4,0,4,4,8
 db 14,17,23,21,23,16,14
 db 4,10,17,0,0,0,0
 db 8,4,2,0,0,0,0
 db 2,4,4,8,4,4,2
 db 8,4,4,2,4,4,8
 db 0,0,9,22,0,0,0

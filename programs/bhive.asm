; bhive.asm - BHive - Burrows GUI File Manager
; Read-only directory browser. File operations are not implemented yet.

%define ROWS 16
%define LIMIT 512
%define NAME_LEN 256
%define WIN_W 640
%define WIN_H 360

%include "syscalls.inc"
%include "lib/gui.inc"

start:
        ; Create window
        mov eax, 80
        mov ebx, 50
        mov ecx, WIN_W
        mov edx, WIN_H
        mov esi, title_str
        call gui_create_window
        cmp eax, -1
        je .exit
        mov [win_id], eax

        ; Load directory listing
        call load_dir

.main_loop:
        call gui_compose
        call draw_content
        call gui_flip

        ; Poll without sleeping first. The desktop's own input loop drains
        ; the shared keyboard queue while the focused application is asleep,
        ; so a program that sleeps between polls loses keystrokes to it.
        ; The preemptive scheduler shares the CPU the same way it does for
        ; bterm and bforager, which poll continuously.
        call gui_poll_event
        cmp eax, EVT_CLOSE
        je .close
        cmp eax, EVT_KEY_PRESS
        jne .check_mouse
        cmp bl, 27
        je .close
        cmp bl, KEY_UP
        je .scroll_up
        cmp bl, KEY_DOWN
        je .scroll_down
        cmp bl, KEY_F5
        je .refresh
        jmp .main_loop

.check_mouse:
        cmp eax, EVT_MOUSE_CLICK
        jne .main_loop
        ; EBX = relative x, ECX = relative y
        cmp ecx, 0
        jl .main_loop
        ; Calculate which file was clicked
        sub ecx, 28            ; header height
        cmp ecx, 0
        jl .main_loop
        mov eax, ecx
        xor edx, edx
        mov ecx, 18            ; row height
        div ecx
        cmp eax, ROWS
        jae .main_loop
        add eax, [scroll_pos]
        cmp eax, [file_count]
        jge .main_loop
        mov [selected], eax
        jmp .main_loop

.scroll_up:
        cmp dword [selected], 0
        jle .main_loop
        dec dword [selected]
        mov eax, [selected]
        cmp eax, [scroll_pos]
        jae .main_loop
        mov [scroll_pos], eax
        jmp .main_loop

.scroll_down:
        mov eax, [selected]
        inc eax
        cmp eax, [file_count]
        jae .main_loop
        mov [selected], eax
        sub eax, ROWS - 1
        jle .main_loop
        cmp eax, [scroll_pos]
        jbe .main_loop
        mov [scroll_pos], eax
        jmp .main_loop

.refresh:
        call load_dir
        jmp .main_loop

.close:
        mov eax, [win_id]
        call gui_destroy_window
.exit:
        mov eax, SYS_EXIT
        xor ebx, ebx
        int 0x80

;---------------------------------------
; draw_content
;---------------------------------------
draw_content:
        pushad
        ; Background
        mov eax, [win_id]
        mov ebx, 0
        mov ecx, 0
        mov edx, WIN_W
        mov esi, WIN_H
        mov edi, 0x00FFFFFF
        call gui_fill_rect

        ; Header
        mov eax, [win_id]
        mov ebx, 0
        mov ecx, 0
        mov edx, WIN_W
        mov esi, 24
        mov edi, 0x00E0E0E0
        call gui_fill_rect

        ; Path/title
        mov eax, [win_id]
        mov ebx, 8
        mov ecx, 4
        mov esi, path_display
        mov edi, 0x00000000
        call gui_draw_text

        ; Item count
        mov eax, [win_id]
        mov ebx, 488
        mov ecx, 4
        mov esi, count_display
        mov edi, 0x00606060
        call gui_draw_text

        ; Draw files
        xor ecx, ecx           ; visible index
        mov ebx, [scroll_pos]  ; file index
.draw_file:
        cmp ecx, ROWS          ; max visible
        jge .draw_done
        cmp ebx, [file_count]
        jge .draw_done

        ; Highlight selected
        push ecx
        push ebx
        cmp ebx, [selected]
        jne .no_hl
        mov eax, [win_id]
        push ecx
        imul ecx, 18
        add ecx, 28
        mov ebx, 0
        mov edx, WIN_W
        mov esi, 18
        mov edi, 0x003060A0
        call gui_fill_rect
        pop ecx
.no_hl:
        pop ebx
        pop ecx

        ; Draw a type marker and a clipped display name. Retain the full
        ; name in the snapshot; the visible text is never a path operand.
        push ecx
        push ebx
        mov eax, ebx
        shl eax, 8
        lea esi, [file_names + eax]
        mov edi, row_text
        mov al, ' '
        cmp byte [file_types + ebx], FTYPE_DIR
        jne .marker
        mov al, '/'
.marker:
        stosb
        mov al, ' '
        stosb
        mov edx, 74
.name_loop:
        lodsb
        test al, al
        jz .name_done
        stosb
        dec edx
        jnz .name_loop
        cmp byte [esi], 0
        je .name_done
        mov byte [edi - 1], '~'
.name_done:
        mov byte [edi], 0
        mov edi, 0x00202B38
        cmp ebx, [selected]
        jne .text_color
        mov edi, 0x00FFFFFF
.text_color:
        mov eax, [win_id]
        mov ebx, 8
        imul ecx, 18
        add ecx, 30
        mov esi, row_text
        call gui_draw_text
        pop ebx
        pop ecx

        inc ecx
        inc ebx
        jmp .draw_file

.draw_done:
        cmp dword [file_count], 0
        jne .footer
        mov eax, [win_id]
        mov ebx, 8
        mov ecx, 34
        mov esi, empty_text
        mov edi, 0x00405060
        call gui_draw_text
.footer:
        ; Keyboard hint
        mov eax, [win_id]
        mov ebx, 8
        mov ecx, 336
        mov esi, scroll_hint
        mov edi, 0x00405060
        call gui_draw_text

        popad
        ret

;---------------------------------------
; load_dir - Load current directory listing
;---------------------------------------
load_dir:
        pushad
        cld
        mov dword [file_count], 0
        mov dword [scroll_pos], 0
        mov dword [selected], -1
        mov eax, SYS_GETCWD
        mov ebx, cwd_buf
        int 0x80
        mov esi, cwd_buf
        mov edi, path_display
        mov ecx, 58
.path_loop:
        lodsb
        test al, al
        jz .path_done
        stosb
        loop .path_loop
        cmp byte [esi], 0
        je .path_done
        mov byte [edi - 1], '~'
.path_done:
        mov byte [edi], 0
        xor ebp, ebp
.ld_loop:
        mov eax, SYS_READDIR
        mov ebx, dir_entry_buf
        mov ecx, ebp
        int 0x80
        ; ECX is the returned size, NOT the next entry index.
        cmp eax, -1
        je .ld_done
        test eax, eax
        jz .ld_next
        cmp byte [dir_entry_buf], 0
        je .ld_next
        mov ebx, [file_count]
        cmp ebx, LIMIT
        jae .ld_done
        mov [file_types + ebx], al
        mov eax, ebx
        shl eax, 8
        lea edi, [file_names + eax]
        mov esi, dir_entry_buf
        mov ecx, NAME_LEN / 4
        rep movsd
        inc dword [file_count]
.ld_next:
        inc ebp
        cmp ebp, LIMIT
        jb .ld_loop
.ld_done:
        cmp dword [file_count], 0
        je .count
        mov dword [selected], 0
.count:
        ; Decimal count (up to 512).
        mov eax, [file_count]
        mov edi, count_digits + 2
        mov ebx, 10
        mov ecx, 3
.digit:
        xor edx, edx
        div ebx
        add dl, '0'
        mov [edi], dl
        dec edi
        loop .digit
        ; Build the visible "Items: NNN" label from the same digits, so the
        ; window and the diagnostic marker can never disagree.
        mov esi, count_label
        mov edi, count_display
        mov ecx, count_label_len
.cdl:
        movsb
        loop .cdl
        mov esi, count_digits
        mov ecx, 3
.cdd:
        movsb
        loop .cdd
        mov byte [edi], 0
        ; A diagnostic count only, never filenames or paths.
        mov eax, SYS_SERIAL
        mov ebx, log_count
        int 0x80
        mov eax, SYS_SERIAL
        mov ebx, count_digits
        int 0x80
        mov eax, SYS_SERIAL
        mov ebx, log_nl
        int 0x80
        popad
        ret

title_str:      db "BHive - Directory browser", 0
count_label:    db "Items: "
count_label_len equ $ - count_label
count_digits:   db "000", 0
count_display:  times 16 db 0
scroll_hint:    db "Up/Down: select   F5: refresh   Esc: close   /: directory", 0
empty_text:     db "No entries in this directory.", 0
log_count:      db "[bhive] entries ", 0
log_nl:         db 13,10,0
win_id:         dd 0
file_count:     dd 0
scroll_pos:     dd 0
selected:       dd -1
cwd_buf:        times 256 db 0
path_display:   times 59 db 0
row_text:       times 80 db 0
dir_entry_buf:  times NAME_LEN db 0
file_types:     times LIMIT db 0
file_names:     times LIMIT * NAME_LEN db 0

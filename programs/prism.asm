; prism.asm - HB Prism: the bundled local windowing host
;
; Started explicitly by HB Lair's `startprism` command; never auto-started.
; It opens an 800x600x32 Prism session, shows one welcome window drawn through
; the same client ABI other programs use, composites frames while clients may
; create their own windows, and leaves on ESC or q back to HB Lair.
;
; Supported in ABI v1: one session, four windows, opaque fill, 8x16 text,
; pointer display and host-owned keyboard quit. Client input routing, window
; move/resize, z-order and multiple sessions are not implemented and are not
; claimed.
%include "syscalls.inc"
%include "lib/prism.inc"

start:
        call prism_query
        cmp eax, PRISM_ABI_VERSION
        jne .err_abi
        test edx, edx
        jnz .err_abi
        test ebx, 1
        jnz .err_active

        mov dword [mode + PRISM_MQ_WIDTH], 800
        mov dword [mode + PRISM_MQ_HEIGHT], 600
        mov dword [mode + PRISM_MQ_BPP], 32
        mov dword [mode + PRISM_MQ_FLAGS], 0
        mov ecx, mode
        call prism_session_start
        test eax, eax
        jnz .err_start
        mov dword [session_on], 1

        mov eax, SYS_PRINT
        mov ebx, msg_up
        int 0x80

        mov dword [win_req + PRISM_WQ_X], 120
        mov dword [win_req + PRISM_WQ_Y], 100
        mov dword [win_req + PRISM_WQ_W], 320
        mov dword [win_req + PRISM_WQ_H], 160
        mov dword [win_req + PRISM_WQ_TITLE], win_title
        mov dword [win_req + PRISM_WQ_FLAGS], 0
        mov ecx, win_req
        call prism_window_create
        test eax, eax
        js .err_window
        mov [win_id], eax

        ; background
        mov [fill_req + PRISM_FQ_WID], eax
        mov dword [fill_req + PRISM_FQ_X], 0
        mov dword [fill_req + PRISM_FQ_Y], 0
        mov dword [fill_req + PRISM_FQ_W], 320
        mov dword [fill_req + PRISM_FQ_H], 160
        mov dword [fill_req + PRISM_FQ_COLOUR], 0x001E293B
        mov ecx, fill_req
        call prism_window_fill
        test eax, eax
        jnz .err_draw

        ; accent bar
        mov dword [fill_req + PRISM_FQ_X], 12
        mov dword [fill_req + PRISM_FQ_Y], 12
        mov dword [fill_req + PRISM_FQ_W], 296
        mov dword [fill_req + PRISM_FQ_H], 4
        mov dword [fill_req + PRISM_FQ_COLOUR], 0x003B82F6
        mov ecx, fill_req
        call prism_window_fill
        test eax, eax
        jnz .err_draw

        mov dword [text_req + PRISM_TQ_WID], 0
        mov eax, [win_id]
        mov [text_req + PRISM_TQ_WID], eax

        mov dword [text_req + PRISM_TQ_X], 24
        mov dword [text_req + PRISM_TQ_Y], 34
        mov dword [text_req + PRISM_TQ_LEN], 8
        mov dword [text_req + PRISM_TQ_STR], line_title
        mov dword [text_req + PRISM_TQ_COLOUR], 0x00F8FAFC
        mov ecx, text_req
        call prism_window_text
        test eax, eax
        jnz .err_draw

        mov dword [text_req + PRISM_TQ_X], 24
        mov dword [text_req + PRISM_TQ_Y], 64
        mov dword [text_req + PRISM_TQ_LEN], 23
        mov dword [text_req + PRISM_TQ_STR], line_abi
        mov dword [text_req + PRISM_TQ_COLOUR], 0x00CBD5E1
        mov ecx, text_req
        call prism_window_text
        test eax, eax
        jnz .err_draw

        mov dword [text_req + PRISM_TQ_X], 24
        mov dword [text_req + PRISM_TQ_Y], 92
        mov dword [text_req + PRISM_TQ_LEN], 35
        mov dword [text_req + PRISM_TQ_STR], line_exit
        mov dword [text_req + PRISM_TQ_COLOUR], 0x0094A3B8
        mov ecx, text_req
        call prism_window_text
        test eax, eax
        jnz .err_draw

.loop:
        call prism_pump
        test eax, eax
        js .err_pump
        jz .idle
        cmp bl, 27
        je .quit
        cmp bl, 'q'
        je .quit
        cmp bl, 'Q'
        je .quit
.idle:
        mov eax, SYS_YIELD
        int 0x80
        jmp .loop

.quit:
        call prism_session_stop
        mov dword [session_on], 0
        mov eax, SYS_PRINT
        mov ebx, msg_exit
        int 0x80
        xor ebx, ebx
        mov eax, SYS_EXIT
        int 0x80

.err_abi:
        mov ebx, msg_err_abi
        jmp .fail
.err_active:
        mov ebx, msg_err_active
        jmp .fail
.err_start:
        mov ebx, msg_err_start
        jmp .fail
.err_window:
        mov ebx, msg_err_window
        jmp .fail
.err_draw:
        mov ebx, msg_err_draw
        jmp .fail
.err_pump:
        mov ebx, msg_err_pump
.fail:
        mov eax, SYS_PRINT
        int 0x80
        cmp dword [session_on], 0
        je .fail_exit
        call prism_session_stop
        mov dword [session_on], 0
.fail_exit:
        mov eax, SYS_EXIT
        mov ebx, 1
        int 0x80

win_title:  db "HB Prism", 0
line_title: db "HB Prism"
line_abi:   db "Local windowing, ABI v1"
line_exit:  db "Press ESC or q to return to HB Lair"

msg_up:         db "[prism] up abi=1", 10, 0
msg_exit:       db "[prism] exit", 10, 0
msg_err_abi:    db "[prism] error abi", 10, 0
msg_err_active: db "[prism] error already-active", 10, 0
msg_err_start:  db "[prism] error start", 10, 0
msg_err_window: db "[prism] error window", 10, 0
msg_err_draw:   db "[prism] error draw", 10, 0
msg_err_pump:   db "[prism] error pump", 10, 0

mode:       times PRISM_MODE_SIZE db 0
win_req:    times PRISM_WIN_REQ_SIZE db 0
fill_req:   times PRISM_FILL_REQ_SIZE db 0
text_req:   times PRISM_TEXT_REQ_SIZE db 0
win_id:     dd 0
session_on: dd 0

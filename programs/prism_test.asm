; prism_test.asm - HB Prism client ABI and lifecycle tests
;
; Run with no arguments: refuses unsafe calls when no session is active and
; checks the ABI handshake. Run with --client in the background before
; `startprism`: waits for the session, exercises window ownership, invalid
; parameters, create/info/fill/text from a second process, reports
; PRISM_CLIENT_OK and waits for the session to end.
%include "syscalls.inc"
%include "lib/prism.inc"

start:
        mov eax, SYS_GETARGS
        mov ebx, argbuf
        mov ecx, 127
        int 0x80

        mov esi, argbuf
.skip_sp:
        cmp byte [esi], ' '
        jne .check_client
        inc esi
        jmp .skip_sp
.check_client:
        mov edi, client_arg
        call prefix_match
        test eax, eax
        jnz client_mode

        ; ---- No-session refusal and ABI handshake ----
        call prism_query
        mov [q_ver], eax
        mov [q_stat], edx
        mov [q_flags], ebx
        mov [q_maxw], ecx
        mov [q_caps], esi
        cmp dword [q_stat], 0
        jne selftest_fail
        cmp dword [q_ver], PRISM_ABI_VERSION
        jne selftest_fail
        cmp dword [q_maxw], PRISM_MAX_WINDOWS
        jne selftest_fail
        mov eax, [q_caps]
        and eax, PRISM_CAPABILITIES
        cmp eax, PRISM_CAPABILITIES
        jne selftest_fail
        test dword [q_flags], 1
        jnz selftest_fail

        mov eax, SYS_PRINT
        mov ebx, msg_abi_ok
        int 0x80

        mov dword [win_req + PRISM_WQ_X], 100
        mov dword [win_req + PRISM_WQ_Y], 100
        mov dword [win_req + PRISM_WQ_W], 100
        mov dword [win_req + PRISM_WQ_H], 80
        mov dword [win_req + PRISM_WQ_TITLE], 0
        mov dword [win_req + PRISM_WQ_FLAGS], 0
        mov ecx, win_req
        call prism_window_create
        cmp eax, -1
        jne selftest_fail
        cmp edx, PRISM_ERR_NO_SESSION
        jne selftest_fail

        call prism_session_stop
        cmp eax, -1
        jne selftest_fail
        cmp edx, PRISM_ERR_NO_SESSION
        jne selftest_fail

        mov ecx, 0
        call prism_window_destroy
        cmp eax, -1
        jne selftest_fail
        cmp edx, PRISM_ERR_NO_SESSION
        jne selftest_fail

        ; Test no-session pump operation (should clear output key)
        mov eax, SYS_PRISM
        mov ebx, PRISM_OP_PUMP
        xor ecx, ecx
        xor edx, ecx
        xor esi, esi
        xor edi, edi
        int 0x80
        cmp eax, -1
        jne selftest_fail
        cmp edx, PRISM_ERR_NO_SESSION
        jne selftest_fail
        cmp ebx, 0
        jne selftest_fail

        mov eax, SYS_PRISM
        mov ebx, 99
        xor ecx, ecx
        xor edx, edx
        xor esi, esi
        xor edi, edi
        int 0x80
        cmp eax, -1
        jne selftest_fail
        cmp edx, PRISM_ERR_NOT_SUPPORTED
        jne selftest_fail

        mov dword [mode + PRISM_MQ_WIDTH], 800
        mov dword [mode + PRISM_MQ_HEIGHT], 600
        mov dword [mode + PRISM_MQ_BPP], 16
        mov dword [mode + PRISM_MQ_FLAGS], 0
        mov ecx, mode
        call prism_session_start
        cmp eax, -1
        jne selftest_fail
        cmp edx, PRISM_ERR_BAD_PARAM
        jne selftest_fail

        mov dword [mode + PRISM_MQ_BPP], 32
        mov dword [mode + PRISM_MQ_WIDTH], 16
        mov dword [mode + PRISM_MQ_HEIGHT], 16
        mov ecx, mode
        call prism_session_start
        cmp eax, -1
        jne selftest_fail
        cmp edx, PRISM_ERR_BAD_PARAM
        jne selftest_fail

        xor ecx, ecx
        call prism_session_start
        cmp eax, -1
        jne selftest_fail
        cmp edx, PRISM_ERR_BAD_PARAM
        jne selftest_fail

        mov eax, SYS_PRINT
        mov ebx, msg_selftest_ok
        int 0x80
        xor ebx, ebx
        mov eax, SYS_EXIT
        int 0x80

selftest_fail:
        mov eax, SYS_PRINT
        mov ebx, msg_selftest_fail
        int 0x80
        mov eax, SYS_EXIT
        mov ebx, 1
        int 0x80

;=======================================================================
; Client mode: runs while the Prism host owns an active session
;=======================================================================
client_mode:
        mov ebp, 0
.wait_session:
        call prism_query
        test edx, edx
        jnz .fail
        test ebx, 1
        jnz .session_up
        mov eax, SYS_SLEEP
        mov ebx, 1
        int 0x80
        inc ebp
        cmp ebp, 4000
        jb .wait_session
        mov ebx, msg_fail_timeout
        jmp .fail_msg
.session_up:
        mov ebp, 0
.wait_hostwin:
        call prism_session_stats
        test eax, eax
        jnz .fail_stats
        cmp esi, 1
        jae .hostwin_ready
        mov eax, SYS_SLEEP
        mov ebx, 1
        int 0x80
        inc ebp
        cmp ebp, 2000
        jb .wait_hostwin
        mov ebx, msg_fail_hostwin
        jmp .fail_msg
.hostwin_ready:
        ; Slot 0 belongs to the host: a client may not destroy it.
        mov ecx, 0
        call prism_window_destroy
        cmp eax, -1
        jne .fail
        cmp edx, PRISM_ERR_NOT_OWNER
        jne .fail

        ; Invalid geometry is refused without allocating.
        mov dword [win_req + PRISM_WQ_X], 460
        mov dword [win_req + PRISM_WQ_Y], 380
        mov dword [win_req + PRISM_WQ_W], 0
        mov dword [win_req + PRISM_WQ_H], 120
        mov dword [win_req + PRISM_WQ_TITLE], client_title
        mov dword [win_req + PRISM_WQ_FLAGS], 0
        mov ecx, win_req
        call prism_window_create
        cmp eax, -1
        jne .fail
        cmp edx, PRISM_ERR_BAD_PARAM
        jne .fail

        mov dword [win_req + PRISM_WQ_W], PRISM_MAX_WINDOW_W + 1
        mov ecx, win_req
        call prism_window_create
        cmp eax, -1
        jne .fail
        cmp edx, PRISM_ERR_BAD_PARAM
        jne .fail

        mov dword [win_req + PRISM_WQ_W], 240
        mov dword [win_req + PRISM_WQ_X], 799
        mov ecx, win_req
        call prism_window_create
        cmp eax, -1
        jne .fail
        cmp edx, PRISM_ERR_BAD_PARAM
        jne .fail

        mov dword [win_req + PRISM_WQ_X], 460
        mov ecx, win_req
        call prism_window_create
        cmp eax, -1
        je .fail
        cmp eax, PRISM_MAX_WINDOWS
        jae .fail
        mov [win_id], eax

        mov ecx, eax
        mov edx, win_info
        call prism_window_info
        test eax, eax
        jnz .fail
        test edx, edx
        jnz .fail
        cmp dword [win_info + PRISM_INFO_X], 460
        jne .fail
        cmp dword [win_info + PRISM_INFO_Y], 380
        jne .fail
        cmp dword [win_info + PRISM_INFO_W], 240
        jne .fail
        cmp dword [win_info + PRISM_INFO_H], 120
        jne .fail
        cmp dword [win_info + PRISM_INFO_OWNER], 0
        je .fail
        cmp dword [win_info + PRISM_INFO_FLAGS], 1
        jne .fail
        mov esi, win_info + PRISM_INFO_TITLE
        mov edi, client_title
        call streq
        test eax, eax
        jz .fail

        mov eax, [win_id]
        mov [fill_req + PRISM_FQ_WID], eax
        mov dword [fill_req + PRISM_FQ_X], 0
        mov dword [fill_req + PRISM_FQ_Y], 0
        mov dword [fill_req + PRISM_FQ_W], 240
        mov dword [fill_req + PRISM_FQ_H], 120
        mov dword [fill_req + PRISM_FQ_COLOUR], 0x001E293B
        mov ecx, fill_req
        call prism_window_fill
        test eax, eax
        jnz .fail

        mov dword [fill_req + PRISM_FQ_X], 10
        mov dword [fill_req + PRISM_FQ_Y], 10
        mov dword [fill_req + PRISM_FQ_W], 220
        mov dword [fill_req + PRISM_FQ_H], 4
        mov dword [fill_req + PRISM_FQ_COLOUR], 0x0022C55E
        mov ecx, fill_req
        call prism_window_fill
        test eax, eax
        jnz .fail

        mov eax, [win_id]
        mov [text_req + PRISM_TQ_WID], eax
        mov dword [text_req + PRISM_TQ_X], 16
        mov dword [text_req + PRISM_TQ_Y], 26
        mov dword [text_req + PRISM_TQ_LEN], 13
        mov dword [text_req + PRISM_TQ_STR], line_client
        mov dword [text_req + PRISM_TQ_COLOUR], 0x00F8FAFC
        mov ecx, text_req
        call prism_window_text
        test eax, eax
        jnz .fail

        ; A rectangle past the window edge is refused.
        mov dword [fill_req + PRISM_FQ_X], 200
        mov dword [fill_req + PRISM_FQ_Y], 0
        mov dword [fill_req + PRISM_FQ_W], 100
        mov dword [fill_req + PRISM_FQ_H], 10
        mov ecx, fill_req
        call prism_window_fill
        cmp eax, -1
        jne .fail
        cmp edx, PRISM_ERR_BAD_PARAM
        jne .fail

        mov eax, SYS_PRINT
        mov ebx, msg_client_ok
        int 0x80

        mov ebp, 0
.wait_stop:
        call prism_query
        test edx, edx
        jnz .fail
        test ebx, 1
        jz .stopped
        mov eax, SYS_SLEEP
        mov ebx, 1
        int 0x80
        inc ebp
        cmp ebp, 6000
        jb .wait_stop
        mov ebx, msg_fail_stop
        jmp .fail_msg
.stopped:
        mov eax, SYS_PRINT
        mov ebx, msg_client_done
        int 0x80
        xor ebx, ebx
        mov eax, SYS_EXIT
        int 0x80

.fail_stats:
        mov ebx, msg_fail_stats
        jmp .fail_msg
.fail:
        mov ebx, msg_fail_generic
.fail_msg:
        mov eax, SYS_PRINT
        int 0x80
        mov eax, SYS_EXIT
        mov ebx, 1
        int 0x80

;-----------------------------------------------------------------------
; prefix_match - does ESI start with EDI, followed by space or NUL?
;   Out: EAX=1 match, 0 no
;-----------------------------------------------------------------------
prefix_match:
        push esi
        push edi
.loop:
        mov al, [edi]
        test al, al
        jz .matched
        cmp al, [esi]
        jne .no
        inc esi
        inc edi
        jmp .loop
.matched:
        mov al, [esi]
        test al, al
        jz .yes
        cmp al, ' '
        je .yes
.no:
        pop edi
        pop esi
        xor eax, eax
        ret
.yes:
        pop edi
        pop esi
        mov eax, 1
        ret

;-----------------------------------------------------------------------
; streq - compare two NUL-terminated strings
;   In : ESI, EDI. Out: EAX=1 equal, 0 not
;-----------------------------------------------------------------------
streq:
        push esi
        push edi
.loop:
        mov al, [esi]
        cmp al, [edi]
        jne .no
        test al, al
        jz .yes
        inc esi
        inc edi
        jmp .loop
.no:
        pop edi
        pop esi
        xor eax, eax
        ret
.yes:
        pop edi
        pop esi
        mov eax, 1
        ret

client_arg:   db "--client", 0
client_title: db "Prism Client", 0
line_client:  db "Client window", 0

msg_abi_ok:       db "PRISM_ABI_OK", 10, 0
msg_selftest_ok:  db "PRISM_SELFTEST_OK", 10, 0
msg_selftest_fail: db "PRISM_SELFTEST_FAIL", 10, 0
msg_client_ok:    db "PRISM_CLIENT_OK", 10, 0
msg_client_done:  db "PRISM_CLIENT_DONE", 10, 0
msg_fail_generic: db "PRISM_CLIENT_FAIL", 10, 0
msg_fail_timeout: db "PRISM_CLIENT_FAIL timeout", 10, 0
msg_fail_hostwin: db "PRISM_CLIENT_FAIL hostwin", 10, 0
msg_fail_stats:   db "PRISM_CLIENT_FAIL stats", 10, 0
msg_fail_stop:    db "PRISM_CLIENT_FAIL stop", 10, 0

argbuf:      times 512 db 0
q_ver:       dd 0
q_stat:      dd 0
q_flags:     dd 0
q_maxw:      dd 0
q_caps:      dd 0
mode:        times PRISM_MODE_SIZE db 0
win_req:     times PRISM_WIN_REQ_SIZE db 0
fill_req:    times PRISM_FILL_REQ_SIZE db 0
text_req:    times PRISM_TEXT_REQ_SIZE db 0
win_info:    times PRISM_INFO_SIZE db 0
win_id:      dd 0

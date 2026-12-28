;=======================================================================
; prism.inc - HB Prism client ABI (user-space wrappers)
;
; HB Prism is an explicit local windowing session started with `startprism`.
; Clients call the SYS_PRISM syscall (210) through these wrappers. The kernel
; side lives in kernel/prism.inc; tools/check_prism_abi.py keeps the two
; copies of every constant and structure offset identical.
;
; Return contract for every call:
;   EAX = result (>= 0 success, -1 failure)
;   EDX = 0 on success, else a PRISM_ERR_* code
;   EBX/ECX/ESI/EDI = op-specific outputs (documented per call)
;
; Prism v1 is deliberately small: one session, up to PRISM_MAX_WINDOWS
; windows, opaque fill, 8x16 text, read-back of window metadata and a host
; pump that composites the frame and delivers keys to the session owner.
; Client input routing, move/resize and z-order are not part of v1.
;=======================================================================

%ifndef PRISM_LIB_INC
%define PRISM_LIB_INC

PRISM_ABI_VERSION equ 1

PRISM_OP_QUERY          equ 0
PRISM_OP_SESSION_START  equ 1
PRISM_OP_SESSION_STOP   equ 2
PRISM_OP_SESSION_STATS  equ 3
PRISM_OP_WINDOW_CREATE  equ 4
PRISM_OP_WINDOW_DESTROY equ 5
PRISM_OP_WINDOW_INFO    equ 6
PRISM_OP_WINDOW_FILL    equ 7
PRISM_OP_WINDOW_TEXT    equ 8
PRISM_OP_PUMP           equ 9
PRISM_OP_COUNT          equ 10

PRISM_ERR_OK            equ 0
PRISM_ERR_NOT_SUPPORTED equ 1
PRISM_ERR_NO_SESSION    equ 2
PRISM_ERR_SESSION_ACTIVE equ 3
PRISM_ERR_NOT_OWNER     equ 4
PRISM_ERR_BAD_PARAM     equ 5
PRISM_ERR_NO_WINDOW     equ 6
PRISM_ERR_NO_MEMORY     equ 7
PRISM_ERR_NO_DISPLAY    equ 8

PRISM_CAP_SESSION       equ 1
PRISM_CAP_WINDOWS       equ 2
PRISM_CAP_WINDOW_FILL   equ 4
PRISM_CAP_WINDOW_TEXT   equ 8
PRISM_CAP_COMPOSITE     equ 16
PRISM_CAP_POINTER       equ 32
PRISM_CAPABILITIES      equ (PRISM_CAP_SESSION | PRISM_CAP_WINDOWS | \
                             PRISM_CAP_WINDOW_FILL | PRISM_CAP_WINDOW_TEXT | \
                             PRISM_CAP_COMPOSITE | PRISM_CAP_POINTER)

PRISM_MAX_WINDOWS   equ 4
PRISM_MIN_WINDOW_W  equ 64
PRISM_MIN_WINDOW_H  equ 48
PRISM_MAX_WINDOW_W  equ 640
PRISM_MAX_WINDOW_H  equ 480
PRISM_MAX_WINDOW_PAGES equ 1024
PRISM_MAX_TITLE     equ 31
PRISM_TITLE_BUF     equ 32
PRISM_MAX_TEXT      equ 128
PRISM_TITLE_H       equ 18
PRISM_MIN_MODE_W    equ 320
PRISM_MAX_MODE_W    equ 1024
PRISM_MIN_MODE_H    equ 200
PRISM_MAX_MODE_H    equ 768

; prism_mode (16 bytes): ECX -> struct for prism_session_start
PRISM_MODE_SIZE     equ 16
PRISM_MQ_WIDTH      equ 0
PRISM_MQ_HEIGHT     equ 4
PRISM_MQ_BPP        equ 8
PRISM_MQ_FLAGS      equ 12

; prism_window_req (24 bytes): ECX -> struct for prism_window_create
PRISM_WIN_REQ_SIZE  equ 24
PRISM_WQ_X          equ 0
PRISM_WQ_Y          equ 4
PRISM_WQ_W          equ 8
PRISM_WQ_H          equ 12
PRISM_WQ_TITLE      equ 16
PRISM_WQ_FLAGS      equ 20

; prism_fill_req (24 bytes): ECX -> struct for prism_window_fill
PRISM_FILL_REQ_SIZE equ 24
PRISM_FQ_WID        equ 0
PRISM_FQ_X          equ 4
PRISM_FQ_Y          equ 8
PRISM_FQ_W          equ 12
PRISM_FQ_H          equ 16
PRISM_FQ_COLOUR     equ 20

; prism_text_req (24 bytes): ECX -> struct for prism_window_text
PRISM_TEXT_REQ_SIZE equ 24
PRISM_TQ_WID        equ 0
PRISM_TQ_X          equ 4
PRISM_TQ_Y          equ 8
PRISM_TQ_LEN        equ 12
PRISM_TQ_STR        equ 16
PRISM_TQ_COLOUR     equ 20

; prism_window_info (64 bytes): EDX -> output for prism_window_info
PRISM_INFO_SIZE     equ 64
PRISM_INFO_X        equ 0
PRISM_INFO_Y        equ 4
PRISM_INFO_W        equ 8
PRISM_INFO_H        equ 12
PRISM_INFO_OWNER    equ 16
PRISM_INFO_FLAGS    equ 20
PRISM_INFO_TITLE    equ 24
PRISM_INFO_RESERVED equ 56

;-----------------------------------------------------------------------
; prism_query - ABI handshake
;   Out: EAX=ABI version, EDX=0, EBX=flags (bit 0 session active),
;        ECX=max windows, ESI=capability bits, EDI=0
;-----------------------------------------------------------------------
prism_query:
        mov eax, SYS_PRISM
        mov ebx, PRISM_OP_QUERY
        xor ecx, ecx
        xor edx, edx
        xor esi, esi
        xor edi, edi
        int 0x80
        ret

;-----------------------------------------------------------------------
; prism_session_start - enter a Prism session (usually the host only)
;   In : ECX -> prism_mode
;   Out: EAX=0/-1, EDX=status
;-----------------------------------------------------------------------
prism_session_start:
        mov eax, SYS_PRISM
        mov ebx, PRISM_OP_SESSION_START
        xor edx, edx
        xor esi, esi
        xor edi, edi
        int 0x80
        ret

;-----------------------------------------------------------------------
; prism_session_stop - leave the session and restore text mode (owner only)
;   Out: EAX=0/-1, EDX=status
;-----------------------------------------------------------------------
prism_session_stop:
        mov eax, SYS_PRISM
        mov ebx, PRISM_OP_SESSION_STOP
        xor ecx, ecx
        xor edx, edx
        xor esi, esi
        xor edi, edi
        int 0x80
        ret

;-----------------------------------------------------------------------
; prism_session_stats - session geometry and window accounting
;   Out: EAX=0, EDX=0, EBX=width, ECX=height, ESI=window count,
;        EDI=window buffer pages
;-----------------------------------------------------------------------
prism_session_stats:
        mov eax, SYS_PRISM
        mov ebx, PRISM_OP_SESSION_STATS
        xor ecx, ecx
        xor edx, edx
        xor esi, esi
        xor edi, edi
        int 0x80
        ret

;-----------------------------------------------------------------------
; prism_window_create - create a window owned by the caller
;   In : ECX -> prism_window_req
;   Out: EAX=window id (0..PRISM_MAX_WINDOWS-1) or -1, EDX=status
;-----------------------------------------------------------------------
prism_window_create:
        mov eax, SYS_PRISM
        mov ebx, PRISM_OP_WINDOW_CREATE
        xor edx, edx
        xor esi, esi
        xor edi, edi
        int 0x80
        ret

;-----------------------------------------------------------------------
; prism_window_destroy - destroy a window the caller owns
;   In : ECX = window id
;   Out: EAX=0/-1, EDX=status
;-----------------------------------------------------------------------
prism_window_destroy:
        mov eax, SYS_PRISM
        mov ebx, PRISM_OP_WINDOW_DESTROY
        xor edx, edx
        xor esi, esi
        xor edi, edi
        int 0x80
        ret

;-----------------------------------------------------------------------
; prism_window_info - read back a window's metadata
;   In : ECX = window id, EDX -> prism_window_info (64 bytes)
;   Out: EAX=0/-1, EDX=status
;-----------------------------------------------------------------------
prism_window_info:
        mov eax, SYS_PRISM
        mov ebx, PRISM_OP_WINDOW_INFO
        xor esi, esi
        xor edi, edi
        int 0x80
        ret

;-----------------------------------------------------------------------
; prism_window_fill - fill an opaque rectangle in a window's content area
;   In : ECX -> prism_fill_req
;   Out: EAX=0/-1, EDX=status
;-----------------------------------------------------------------------
prism_window_fill:
        mov eax, SYS_PRISM
        mov ebx, PRISM_OP_WINDOW_FILL
        xor edx, edx
        xor esi, esi
        xor edi, edi
        int 0x80
        ret

;-----------------------------------------------------------------------
; prism_window_text - draw 8x16 text in a window's content area
;   In : ECX -> prism_text_req
;   Out: EAX=0/-1, EDX=status
;-----------------------------------------------------------------------
prism_window_text:
        mov eax, SYS_PRISM
        mov ebx, PRISM_OP_WINDOW_TEXT
        xor edx, edx
        xor esi, esi
        xor edi, edi
        int 0x80
        ret

;-----------------------------------------------------------------------
; prism_pump - host frame step: composite, present, poll one key
;   Out: EAX=0 (idle) or 1 (key event) or -1 (error), EBX=key byte, EDX=status
;-----------------------------------------------------------------------
prism_pump:
        mov eax, SYS_PRISM
        mov ebx, PRISM_OP_PUMP
        xor ecx, ecx
        xor edx, edx
        xor esi, esi
        xor edi, edi
        int 0x80
        ret

%endif ; PRISM_LIB_INC

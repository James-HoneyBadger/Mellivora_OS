;=======================================================================
; prism.inc - HB Prism: the lightweight local windowing foundation
;
; HB Prism is an opt-in graphics session started explicitly from HB Lair
; (`startprism`). It is not a desktop, not Burrows, not an auto-started shell
; and not a network display. A small host program owns the session, enters a
; 32-bpp VBE mode, and composites client windows into the existing shadow
; framebuffer through the display engine (gfx.inc). Clients reach the session
; through one syscall, SYS_PRISM, using the versioned ABI below.
;
; What v1 supports, and nothing more:
;   * one active session at a time, owned by the task that started it;
;   * a bounded window table (PRISM_MAX_WINDOWS) with kernel-owned 32-bpp
;     back buffers; clients draw through validated syscalls, never by mapping
;     kernel memory;
;   * window creation/destruction, opaque fill, 8x16 text, window query;
;   * compositing of every window plus the mouse pointer to the shadow buffer
;     and presentation to the linear framebuffer;
;   * non-blocking keyboard delivery to the session owner from the pump call.
;
; Not claimed in v1: client input routing, window move/resize, z-order
; changes, damage tracking, overlapping-window redraw optimisation, Alpha
; blending, multiple sessions, network display, or SMP-serialised state
; beyond the single Prism lock below.
;
; The ABI constants here must match programs/lib/prism.inc; tools/
; check_prism_abi.py compares the two copies.
;=======================================================================

%ifndef PRISM_INC
%define PRISM_INC

; Lock rank: above nothing this file takes except the frame allocator (400)
; and the slab (390), so taking prism_lock and then pmm_lock is ordered.
RANK_PRISM      equ 350

PRISM_ABI_VERSION equ 1

; Operation numbers (SYS_PRISM: EBX=op, ECX/EDX/ESI/EDI = args)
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

; Status returned in EDX: 0 success, else one of these.
PRISM_ERR_OK            equ 0
PRISM_ERR_NOT_SUPPORTED equ 1
PRISM_ERR_NO_SESSION    equ 2
PRISM_ERR_SESSION_ACTIVE equ 3
PRISM_ERR_NOT_OWNER     equ 4
PRISM_ERR_BAD_PARAM     equ 5
PRISM_ERR_NO_WINDOW     equ 6
PRISM_ERR_NO_MEMORY     equ 7
PRISM_ERR_NO_DISPLAY    equ 8

; Capability bits reported by PRISM_OP_QUERY in ESI.
PRISM_CAP_SESSION       equ 1
PRISM_CAP_WINDOWS       equ 2
PRISM_CAP_WINDOW_FILL   equ 4
PRISM_CAP_WINDOW_TEXT   equ 8
PRISM_CAP_COMPOSITE     equ 16
PRISM_CAP_POINTER       equ 32
PRISM_CAPABILITIES      equ (PRISM_CAP_SESSION | PRISM_CAP_WINDOWS | \
                             PRISM_CAP_WINDOW_FILL | PRISM_CAP_WINDOW_TEXT | \
                             PRISM_CAP_COMPOSITE | PRISM_CAP_POINTER)

; Limits.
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

; Request structures (all u32 fields, little-endian; offsets published to
; clients through programs/lib/prism.inc).
PRISM_MODE_SIZE     equ 16
PRISM_MQ_WIDTH      equ 0
PRISM_MQ_HEIGHT     equ 4
PRISM_MQ_BPP        equ 8
PRISM_MQ_FLAGS      equ 12

PRISM_WIN_REQ_SIZE  equ 24
PRISM_WQ_X          equ 0
PRISM_WQ_Y          equ 4
PRISM_WQ_W          equ 8
PRISM_WQ_H          equ 12
PRISM_WQ_TITLE      equ 16
PRISM_WQ_FLAGS      equ 20

PRISM_FILL_REQ_SIZE equ 24
PRISM_FQ_WID        equ 0
PRISM_FQ_X          equ 4
PRISM_FQ_Y          equ 8
PRISM_FQ_W          equ 12
PRISM_FQ_H          equ 16
PRISM_FQ_COLOUR     equ 20

PRISM_TEXT_REQ_SIZE equ 24
PRISM_TQ_WID        equ 0
PRISM_TQ_X          equ 4
PRISM_TQ_Y          equ 8
PRISM_TQ_LEN        equ 12
PRISM_TQ_STR        equ 16
PRISM_TQ_COLOUR     equ 20

PRISM_INFO_SIZE     equ 64
PRISM_INFO_X        equ 0
PRISM_INFO_Y        equ 4
PRISM_INFO_W        equ 8
PRISM_INFO_H        equ 12
PRISM_INFO_OWNER    equ 16
PRISM_INFO_FLAGS    equ 20
PRISM_INFO_TITLE    equ 24
PRISM_INFO_RESERVED equ 56

; Window record layout (kernel-private).
PRISM_WIN_FLAGS     equ 0
PRISM_WIN_ACTIVE    equ 1
PRISM_WIN_OWNER     equ 4
PRISM_WIN_X         equ 8
PRISM_WIN_Y         equ 12
PRISM_WIN_W         equ 16
PRISM_WIN_H         equ 20
PRISM_WIN_PITCH     equ 24
PRISM_WIN_BUF       equ 28
PRISM_WIN_PAGES     equ 32
PRISM_WIN_TITLE_LEN equ 36
PRISM_WIN_TITLE     equ 40
PRISM_WIN_SIZE      equ 80

; Colours (0x00RRGGBB).
PRISM_DESKTOP_COLOUR      equ 0x00161B26
PRISM_BORDER_COLOUR       equ 0x003B82F6
PRISM_TITLE_COLOUR        equ 0x00243B63
PRISM_TITLE_TEXT_COLOUR   equ 0x00F8FAFC
PRISM_POINTER_COLOUR      equ 0x00FFFFFF
PRISM_POINTER_SHADOW      equ 0x00000000

;-----------------------------------------------------------------------
; sys_prism - the one syscall: EAX=210, EBX=op, ECX/EDX/ESI/EDI = args
;
; Return contract: EAX result (>=0 success, -1 failure), EDX status
; (PRISM_ERR_*), and op-specific values in EBX/ECX/ESI/EDI.
;-----------------------------------------------------------------------
sys_prism:
        pushad
        mov eax, [esp + 16]             ; EBX = op
        mov ebx, [esp + 24]             ; ECX = arg1
        mov ecx, [esp + 20]             ; EDX = arg2
        mov edx, [esp + 4]              ; ESI = arg3
        mov esi, [esp + 0]              ; EDI = arg4
        call prism_op
        mov [esp + 28], eax
        mov [esp + 20], edx
        mov [esp + 16], ebx
        mov [esp + 24], ecx
        mov [esp + 4], esi
        mov [esp + 0], edi
        popad
        iretd

;-----------------------------------------------------------------------
; prism_op - serialised dispatch for the Prism ABI
;   In : EAX=op, EBX=arg1, ECX=arg2, EDX=arg3, ESI=arg4
;   Out: EAX, EDX, EBX, ECX, ESI, EDI as returned by the handler
;-----------------------------------------------------------------------
prism_op:
        pushad
        mov eax, [esp + 28]
        cmp eax, PRISM_OP_COUNT
        jae .op_unknown

        mov edi, prism_lock
        call spin_lock

        mov eax, [esp + 28]
        lea edi, [prism_op_table]
        call [edi + eax * 4]

        mov [esp + 28], eax
        mov [esp + 20], edx
        mov [esp + 16], ebx
        mov [esp + 24], ecx
        mov [esp + 4], esi
        mov [esp + 0], edi

        mov edi, prism_lock
        call spin_unlock
        popad
        ret

.op_unknown:
        mov dword [esp + 28], -1
        mov dword [esp + 20], PRISM_ERR_NOT_SUPPORTED
        mov dword [esp + 16], 0
        mov dword [esp + 24], 0
        mov dword [esp + 4], 0
        mov dword [esp + 0], 0
        popad
        ret

prism_op_table:
        dd prism_h_query
        dd prism_h_session_start
        dd prism_h_session_stop
        dd prism_h_stats
        dd prism_h_window_create
        dd prism_h_window_destroy
        dd prism_h_window_info
        dd prism_h_window_fill
        dd prism_h_window_text
        dd prism_h_pump

;-----------------------------------------------------------------------
; prism_current_pid - caller's process id (thread-group id), 0 for kernel
;-----------------------------------------------------------------------
prism_current_pid:
        call sched_get_current_task
        test eax, eax
        jz .none
        mov eax, [eax + TCB_TGID]
        ret
.none:
        xor eax, eax
        ret

;-----------------------------------------------------------------------
; prism_h_query (PRISM_OP_QUERY)
;   Out: EAX=ABI version, EBX=flags (bit 0 session active), ECX=max windows,
;        EDX=0, ESI=capabilities, EDI=0
;-----------------------------------------------------------------------
prism_h_query:
        mov eax, PRISM_ABI_VERSION
        xor ebx, ebx
        cmp byte [prism_active], 0
        je .not_active
        mov ebx, 1
.not_active:
        mov ecx, PRISM_MAX_WINDOWS
        xor edx, edx
        mov esi, PRISM_CAPABILITIES
        xor edi, edi
        ret

;-----------------------------------------------------------------------
; prism_h_stats (PRISM_OP_SESSION_STATS)
;   Out: EAX=0, EDX=0, EBX=width, ECX=height, ESI=window count,
;        EDI=window buffer pages (0 when no session)
;-----------------------------------------------------------------------
prism_h_stats:
        xor eax, eax
        xor edx, edx
        xor ebx, ebx
        xor ecx, ecx
        xor esi, esi
        xor edi, edi
        cmp byte [prism_active], 0
        je .done
        mov ebx, [prism_width]
        mov ecx, [prism_height]
        mov esi, [prism_window_count]
        mov edi, [prism_window_pages]
.done:
        ret

;-----------------------------------------------------------------------
; prism_h_session_start (PRISM_OP_SESSION_START)
;   In : ECX -> 16-byte prism_mode {width, height, bpp, flags}
;   Out: EAX=0/-1, EDX=status
;-----------------------------------------------------------------------
prism_h_session_start:
        pushad
        mov dword [esp + 28], -1
        mov dword [esp + 20], PRISM_ERR_BAD_PARAM

        cmp byte [prism_active], 0
        je .not_active
        mov dword [esp + 20], PRISM_ERR_SESSION_ACTIVE
        jmp .done
.not_active:
        cmp byte [vbe_available], 0
        jne .have_vbe
        mov dword [esp + 20], PRISM_ERR_NO_DISPLAY
        jmp .done
.have_vbe:
        call prism_current_pid
        test eax, eax
        jz .done
        mov [.ss_owner], eax

        mov eax, ebx                    ; EBX = mode pointer
        mov ecx, PRISM_MODE_SIZE
        call user_range_ok
        jc .done
        mov eax, [ebx + PRISM_MQ_WIDTH]
        mov [.ss_w], eax
        mov eax, [ebx + PRISM_MQ_HEIGHT]
        mov [.ss_h], eax
        mov eax, [ebx + PRISM_MQ_BPP]
        mov [.ss_bpp], eax
        mov eax, [ebx + PRISM_MQ_FLAGS]
        test eax, eax
        jnz .done

        cmp dword [.ss_w], PRISM_MIN_MODE_W
        jb .done
        cmp dword [.ss_w], PRISM_MAX_MODE_W
        ja .done
        cmp dword [.ss_h], PRISM_MIN_MODE_H
        jb .done
        cmp dword [.ss_h], PRISM_MAX_MODE_H
        ja .done
        cmp dword [.ss_bpp], 32
        jne .done

        mov eax, [.ss_w]
        mov ebx, [.ss_h]
        mov ecx, 32
        call vbe_set_mode
        cmp byte [vbe_active], 1
        jne .no_display
        cmp dword [vbe_shadow_buf], 0
        je .no_shadow

        mov byte [prism_active], 1
        mov eax, [.ss_owner]
        mov [prism_owner], eax
        mov eax, [.ss_w]
        mov [prism_width], eax
        mov eax, [.ss_h]
        mov [prism_height], eax
        mov dword [prism_bpp], 32
        mov dword [prism_frame_count], 0
        call prism_clear_window_table
        mov dword [esp + 28], 0
        mov dword [esp + 20], PRISM_ERR_OK
        jmp .done
.no_shadow:
        mov dword [esp + 20], PRISM_ERR_NO_MEMORY
        cmp byte [vbe_active], 0
        je .done
        call vbe_restore_text
        call vga_init
        jmp .done
.no_display:
        mov dword [esp + 20], PRISM_ERR_NO_DISPLAY
.done:
        popad
        ret
.ss_owner: dd 0
.ss_w:     dd 0
.ss_h:     dd 0
.ss_bpp:   dd 0

;-----------------------------------------------------------------------
; prism_h_session_stop (PRISM_OP_SESSION_STOP)
;   Owner only. Tears down every window and returns the display to text mode.
;-----------------------------------------------------------------------
prism_h_session_stop:
        pushad
        mov dword [esp + 28], -1
        mov dword [esp + 20], PRISM_ERR_NO_SESSION
        cmp byte [prism_active], 0
        je .done
        mov dword [esp + 20], PRISM_ERR_NOT_OWNER
        call prism_current_pid
        test eax, eax
        jz .done
        cmp eax, [prism_owner]
        jne .done

        call prism_session_teardown
        cmp byte [vbe_active], 0
        je .already_text
        call vbe_restore_text
        call vga_init
.already_text:
        mov dword [esp + 28], 0
        mov dword [esp + 20], PRISM_ERR_OK
.done:
        popad
        ret

;-----------------------------------------------------------------------
; prism_h_window_create (PRISM_OP_WINDOW_CREATE)
;   In : ECX -> 24-byte prism_window_req {x, y, w, h, title_ptr, flags}
;   Out: EAX=window id (0..PRISM_MAX_WINDOWS-1) or -1, EDX=status
;-----------------------------------------------------------------------
prism_h_window_create:
        pushad
        mov dword [esp + 28], -1
        mov dword [esp + 20], PRISM_ERR_NO_SESSION
        cmp byte [prism_active], 0
        je .done

        mov dword [esp + 20], PRISM_ERR_BAD_PARAM
        call prism_current_pid
        test eax, eax
        jz .done
        mov [.wc_owner], eax

        mov eax, ebx
        mov ecx, PRISM_WIN_REQ_SIZE
        call user_range_ok
        jc .done
        mov eax, [ebx + PRISM_WQ_X]
        mov [.wc_x], eax
        mov eax, [ebx + PRISM_WQ_Y]
        mov [.wc_y], eax
        mov eax, [ebx + PRISM_WQ_W]
        mov [.wc_w], eax
        mov eax, [ebx + PRISM_WQ_H]
        mov [.wc_h], eax
        mov eax, [ebx + PRISM_WQ_TITLE]
        mov [.wc_title], eax
        mov eax, [ebx + PRISM_WQ_FLAGS]
        test eax, eax
        jnz .done

        cmp dword [.wc_w], PRISM_MIN_WINDOW_W
        jb .done
        cmp dword [.wc_w], PRISM_MAX_WINDOW_W
        ja .done
        cmp dword [.wc_h], PRISM_MIN_WINDOW_H
        jb .done
        cmp dword [.wc_h], PRISM_MAX_WINDOW_H
        ja .done

        cmp dword [.wc_x], 1
        jb .done
        cmp dword [.wc_y], PRISM_TITLE_H + 1
        jb .done
        mov eax, [prism_width]
        cmp [.wc_x], eax
        jae .done
        dec eax
        sub eax, [.wc_x]
        cmp [.wc_w], eax
        ja .done
        mov eax, [prism_height]
        cmp [.wc_y], eax
        jae .done
        dec eax
        sub eax, [.wc_y]
        cmp [.wc_h], eax
        ja .done

        xor ebp, ebp
.wc_find_slot:
        cmp ebp, PRISM_MAX_WINDOWS
        jge .wc_no_slot
        mov eax, ebp
        imul eax, PRISM_WIN_SIZE
        lea edi, [prism_windows + eax]
        test dword [edi + PRISM_WIN_FLAGS], PRISM_WIN_ACTIVE
        jz .wc_slot_found
        inc ebp
        jmp .wc_find_slot
.wc_no_slot:
        mov dword [esp + 20], PRISM_ERR_NO_MEMORY
        jmp .done
.wc_slot_found:
        mov eax, [.wc_w]
        imul eax, [.wc_h]
        shl eax, 2
        add eax, 4095
        shr eax, 12
        test eax, eax
        jz .done
        mov [.wc_pages], eax
        mov ecx, [prism_window_pages]
        add ecx, eax
        cmp ecx, PRISM_MAX_WINDOW_PAGES
        ja .wc_no_mem
        mov ecx, eax
        call pmm_alloc_pages
        test eax, eax
        jz .wc_no_mem
        mov [.wc_buf], eax

        mov edi, eax
        mov ecx, [.wc_pages]
        shl ecx, 10
        xor eax, eax
        cld
        rep stosd

        mov eax, ebp
        imul eax, PRISM_WIN_SIZE
        lea edi, [prism_windows + eax]
        mov [.wc_rec], edi
        lea edi, [edi + PRISM_WIN_TITLE]
        mov eax, [.wc_title]
        call prism_copy_title
        jc .wc_title_bad

        mov edi, [.wc_rec]
        mov dword [edi + PRISM_WIN_FLAGS], PRISM_WIN_ACTIVE
        mov eax, [.wc_owner]
        mov [edi + PRISM_WIN_OWNER], eax
        mov eax, [.wc_x]
        mov [edi + PRISM_WIN_X], eax
        mov eax, [.wc_y]
        mov [edi + PRISM_WIN_Y], eax
        mov eax, [.wc_w]
        mov [edi + PRISM_WIN_W], eax
        mov eax, [.wc_w]
        shl eax, 2
        mov [edi + PRISM_WIN_PITCH], eax
        mov eax, [.wc_h]
        mov [edi + PRISM_WIN_H], eax
        mov eax, [.wc_buf]
        mov [edi + PRISM_WIN_BUF], eax
        mov eax, [.wc_pages]
        mov [edi + PRISM_WIN_PAGES], eax

        mov eax, [.wc_pages]
        add [prism_window_pages], eax
        inc dword [prism_window_count]
        mov dword [esp + 28], ebp
        mov dword [esp + 20], PRISM_ERR_OK
        jmp .done
.wc_title_bad:
        mov eax, [.wc_buf]
        mov ecx, [.wc_pages]
        call pmm_free_pages
        jmp .done
.wc_no_mem:
        mov dword [esp + 20], PRISM_ERR_NO_MEMORY
.done:
        popad
        ret
.wc_owner: dd 0
.wc_x:     dd 0
.wc_y:     dd 0
.wc_w:     dd 0
.wc_h:     dd 0
.wc_title: dd 0
.wc_pages: dd 0
.wc_buf:   dd 0
.wc_rec:   dd 0

;-----------------------------------------------------------------------
; prism_h_window_destroy (PRISM_OP_WINDOW_DESTROY)
;   In : ECX = window id; owner only
;-----------------------------------------------------------------------
prism_h_window_destroy:
        pushad
        mov dword [esp + 28], -1
        mov dword [esp + 20], PRISM_ERR_NO_SESSION
        cmp byte [prism_active], 0
        je .done
        mov dword [esp + 20], PRISM_ERR_NO_WINDOW
        cmp ebx, PRISM_MAX_WINDOWS
        jae .done
        mov eax, ebx
        imul eax, PRISM_WIN_SIZE
        lea edi, [prism_windows + eax]
        mov [.wd_rec], edi
        test dword [edi + PRISM_WIN_FLAGS], PRISM_WIN_ACTIVE
        jz .done
        call prism_current_pid
        test eax, eax
        jz .wd_not_owner
        mov edi, [.wd_rec]
        cmp eax, [edi + PRISM_WIN_OWNER]
        jne .wd_not_owner

        mov eax, [edi + PRISM_WIN_BUF]
        mov ecx, [edi + PRISM_WIN_PAGES]
        test eax, eax
        jz .wd_clear
        call pmm_free_pages
.wd_clear:
        mov edi, [.wd_rec]
        mov ecx, [edi + PRISM_WIN_PAGES]
        sub [prism_window_pages], ecx
        dec dword [prism_window_count]
        mov ecx, PRISM_WIN_SIZE / 4
        xor eax, eax
        cld
        rep stosd
        mov dword [esp + 28], 0
        mov dword [esp + 20], PRISM_ERR_OK
        jmp .done
.wd_not_owner:
        mov dword [esp + 20], PRISM_ERR_NOT_OWNER
.done:
        popad
        ret
.wd_rec: dd 0

;-----------------------------------------------------------------------
; prism_h_window_info (PRISM_OP_WINDOW_INFO)
;   In : ECX = window id, EDX -> 64-byte prism_window_info output
;-----------------------------------------------------------------------
prism_h_window_info:
        pushad
        mov dword [esp + 28], -1
        mov dword [esp + 20], PRISM_ERR_NO_SESSION
        cmp byte [prism_active], 0
        je .done
        mov dword [esp + 20], PRISM_ERR_NO_WINDOW
        cmp ebx, PRISM_MAX_WINDOWS
        jae .done
        mov [.wi_dst], ecx
        mov eax, ebx
        imul eax, PRISM_WIN_SIZE
        lea edi, [prism_windows + eax]
        mov [.wi_rec], edi
        test dword [edi + PRISM_WIN_FLAGS], PRISM_WIN_ACTIVE
        jz .done
        mov dword [esp + 20], PRISM_ERR_BAD_PARAM
        mov eax, [.wi_dst]
        mov ecx, PRISM_INFO_SIZE
        call user_range_ok
        jc .done

        mov edi, [.wi_rec]
        mov eax, [.wi_dst]
        mov ecx, [edi + PRISM_WIN_X]
        mov [eax + PRISM_INFO_X], ecx
        mov ecx, [edi + PRISM_WIN_Y]
        mov [eax + PRISM_INFO_Y], ecx
        mov ecx, [edi + PRISM_WIN_W]
        mov [eax + PRISM_INFO_W], ecx
        mov ecx, [edi + PRISM_WIN_H]
        mov [eax + PRISM_INFO_H], ecx
        mov ecx, [edi + PRISM_WIN_OWNER]
        mov [eax + PRISM_INFO_OWNER], ecx
        mov dword [eax + PRISM_INFO_FLAGS], 1
        mov edi, eax
        add edi, PRISM_INFO_TITLE
        mov esi, [.wi_rec]
        add esi, PRISM_WIN_TITLE
        mov ecx, PRISM_TITLE_BUF
        cld
        rep movsb
        mov edi, [.wi_dst]
        mov dword [edi + PRISM_INFO_RESERVED], 0
        mov dword [edi + PRISM_INFO_RESERVED + 4], 0

        mov dword [esp + 28], 0
        mov dword [esp + 20], PRISM_ERR_OK
.done:
        popad
        ret
.wi_dst: dd 0
.wi_rec: dd 0

;-----------------------------------------------------------------------
; prism_h_window_fill (PRISM_OP_WINDOW_FILL)
;   In : ECX -> 24-byte prism_fill_req {wid, x, y, w, h, colour}
;-----------------------------------------------------------------------
prism_h_window_fill:
        pushad
        mov dword [esp + 28], -1
        mov dword [esp + 20], PRISM_ERR_NO_SESSION
        cmp byte [prism_active], 0
        je .done
        mov dword [esp + 20], PRISM_ERR_BAD_PARAM
        mov eax, ebx
        mov ecx, PRISM_FILL_REQ_SIZE
        call user_range_ok
        jc .done
        mov eax, [ebx + PRISM_FQ_WID]
        mov [.wf_wid], eax
        mov eax, [ebx + PRISM_FQ_X]
        mov [.wf_x], eax
        mov eax, [ebx + PRISM_FQ_Y]
        mov [.wf_y], eax
        mov eax, [ebx + PRISM_FQ_W]
        mov [.wf_w], eax
        mov eax, [ebx + PRISM_FQ_H]
        mov [.wf_h], eax
        mov eax, [ebx + PRISM_FQ_COLOUR]
        and eax, 0x00FFFFFF
        mov [.wf_col], eax

        mov dword [esp + 20], PRISM_ERR_NO_WINDOW
        cmp dword [.wf_wid], PRISM_MAX_WINDOWS
        jae .done
        mov eax, [.wf_wid]
        imul eax, PRISM_WIN_SIZE
        lea edi, [prism_windows + eax]
        mov [.wf_rec], edi
        test dword [edi + PRISM_WIN_FLAGS], PRISM_WIN_ACTIVE
        jz .done
        call prism_current_pid
        test eax, eax
        jz .wf_not_owner
        mov edi, [.wf_rec]
        cmp eax, [edi + PRISM_WIN_OWNER]
        jne .wf_not_owner

        mov dword [esp + 20], PRISM_ERR_BAD_PARAM
        mov eax, [edi + PRISM_WIN_W]
        mov [.wf_win_w], eax
        mov eax, [edi + PRISM_WIN_H]
        mov [.wf_win_h], eax
        mov eax, [.wf_x]
        cmp eax, [.wf_win_w]
        jae .done
        mov eax, [.wf_y]
        cmp eax, [.wf_win_h]
        jae .done
        cmp dword [.wf_w], 0
        je .done
        cmp dword [.wf_h], 0
        je .done
        mov eax, [.wf_win_w]
        sub eax, [.wf_x]
        cmp [.wf_w], eax
        ja .done
        mov eax, [.wf_win_h]
        sub eax, [.wf_y]
        cmp [.wf_h], eax
        ja .done

        mov eax, [.wf_y]
        mov edi, [.wf_rec]
        imul eax, [edi + PRISM_WIN_PITCH]
        mov ecx, [.wf_x]
        shl ecx, 2
        add eax, ecx
        add eax, [edi + PRISM_WIN_BUF]
        mov [.wf_rowptr], eax
        mov ebp, [.wf_h]
.wf_row:
        test ebp, ebp
        jz .wf_rows_done
        mov edi, [.wf_rowptr]
        mov eax, [.wf_col]
        mov ecx, [.wf_w]
        cld
        rep stosd
        mov eax, [.wf_rec]
        mov ecx, [eax + PRISM_WIN_PITCH]
        add [.wf_rowptr], ecx
        dec ebp
        jmp .wf_row
.wf_rows_done:
        mov dword [esp + 28], 0
        mov dword [esp + 20], PRISM_ERR_OK
        jmp .done
.wf_not_owner:
        mov dword [esp + 20], PRISM_ERR_NOT_OWNER
.done:
        popad
        ret
.wf_wid:    dd 0
.wf_x:      dd 0
.wf_y:      dd 0
.wf_w:      dd 0
.wf_h:      dd 0
.wf_col:    dd 0
.wf_rec:    dd 0
.wf_win_w:  dd 0
.wf_win_h:  dd 0
.wf_rowptr: dd 0

;-----------------------------------------------------------------------
; prism_h_window_text (PRISM_OP_WINDOW_TEXT)
;   In : ECX -> 24-byte prism_text_req {wid, x, y, len, str_ptr, colour}
;-----------------------------------------------------------------------
prism_h_window_text:
        pushad
        mov dword [esp + 28], -1
        mov dword [esp + 20], PRISM_ERR_NO_SESSION
        cmp byte [prism_active], 0
        je .done
        mov dword [esp + 20], PRISM_ERR_BAD_PARAM
        mov eax, ebx
        mov ecx, PRISM_TEXT_REQ_SIZE
        call user_range_ok
        jc .done
        mov eax, [ebx + PRISM_TQ_WID]
        mov [.wt_wid], eax
        mov eax, [ebx + PRISM_TQ_X]
        mov [.wt_x], eax
        mov eax, [ebx + PRISM_TQ_Y]
        mov [.wt_y], eax
        mov eax, [ebx + PRISM_TQ_LEN]
        mov [.wt_len], eax
        mov eax, [ebx + PRISM_TQ_STR]
        mov [.wt_str], eax
        mov eax, [ebx + PRISM_TQ_COLOUR]
        and eax, 0x00FFFFFF
        mov [.wt_col], eax

        cmp dword [.wt_len], 0
        je .done
        cmp dword [.wt_len], PRISM_MAX_TEXT
        ja .done

        mov dword [esp + 20], PRISM_ERR_NO_WINDOW
        cmp dword [.wt_wid], PRISM_MAX_WINDOWS
        jae .done
        mov eax, [.wt_wid]
        imul eax, PRISM_WIN_SIZE
        lea edi, [prism_windows + eax]
        mov [.wt_rec], edi
        test dword [edi + PRISM_WIN_FLAGS], PRISM_WIN_ACTIVE
        jz .done
        call prism_current_pid
        test eax, eax
        jz .wt_not_owner
        mov edi, [.wt_rec]
        cmp eax, [edi + PRISM_WIN_OWNER]
        jne .wt_not_owner

        mov dword [esp + 20], PRISM_ERR_BAD_PARAM
        mov eax, [edi + PRISM_WIN_W]
        cmp [.wt_x], eax
        jae .done
        mov eax, [edi + PRISM_WIN_H]
        cmp [.wt_y], eax
        jae .done

        mov eax, [.wt_str]
        mov ecx, [.wt_len]
        call user_range_ok
        jc .done
        mov esi, [.wt_str]
        mov edi, prism_text_buf
        mov ecx, [.wt_len]
        cld
        rep movsb
        mov ecx, [.wt_len]
        mov byte [prism_text_buf + ecx], 0

        mov eax, [.wt_rec]
        mov ecx, [eax + PRISM_WIN_W]
        mov [prism_txt_x1], ecx
        mov ecx, [eax + PRISM_WIN_H]
        mov [prism_txt_y1], ecx
        mov eax, [eax + PRISM_WIN_BUF]
        mov ebx, [.wt_rec]
        mov ebx, [ebx + PRISM_WIN_PITCH]
        mov ecx, [.wt_x]
        mov edx, [.wt_y]
        mov esi, prism_text_buf
        mov edi, [.wt_col]
        call prism_text_render

        mov dword [esp + 28], 0
        mov dword [esp + 20], PRISM_ERR_OK
        jmp .done
.wt_not_owner:
        mov dword [esp + 20], PRISM_ERR_NOT_OWNER
.done:
        popad
        ret
.wt_wid: dd 0
.wt_x:   dd 0
.wt_y:   dd 0
.wt_len: dd 0
.wt_str: dd 0
.wt_col: dd 0
.wt_rec: dd 0

;-----------------------------------------------------------------------
; prism_h_pump (PRISM_OP_PUMP)
;   Session owner only. Composites and presents a frame, then polls one key.
;   Out: EAX=0 (no key) or 1 (key press), EBX=key byte, EDX=status
;-----------------------------------------------------------------------
prism_h_pump:
        pushad
        mov dword [esp + 16], 0
        mov dword [esp + 28], -1
        mov dword [esp + 20], PRISM_ERR_NO_SESSION
        cmp byte [prism_active], 0
        je .done
        mov dword [esp + 20], PRISM_ERR_NOT_OWNER
        call prism_current_pid
        test eax, eax
        jz .done
        cmp eax, [prism_owner]
        jne .done

        mov dword [esp + 20], PRISM_ERR_OK
        call prism_compose
        call prism_present
        inc dword [prism_frame_count]

        call kb_pollchar
        or al, al
        jz .no_key
        movzx eax, al
        mov [esp + 16], eax
        mov dword [esp + 28], 1
        jmp .done
.no_key:
        mov dword [esp + 16], 0
        mov dword [esp + 28], 0
.done:
        popad
        ret

;-----------------------------------------------------------------------
; prism_compose - draw the desktop, every window and the pointer
;-----------------------------------------------------------------------
prism_compose:
        pushad
        cmp byte [prism_active], 0
        je .done
        cmp dword [vbe_shadow_buf], 0
        je .done
        call vbe_gfx_target

        xor eax, eax
        xor ebx, ebx
        mov ecx, [vbe_width]
        mov edx, [vbe_height]
        mov esi, PRISM_DESKTOP_COLOUR
        call gfx_fill

        xor ebp, ebp
.win_loop:
        cmp ebp, PRISM_MAX_WINDOWS
        jge .windows_done
        mov eax, ebp
        imul eax, PRISM_WIN_SIZE
        lea edi, [prism_windows + eax]
        mov [.pc_rec], edi
        test dword [edi + PRISM_WIN_FLAGS], PRISM_WIN_ACTIVE
        jz .next_win
        mov eax, [edi + PRISM_WIN_X]
        mov [.pc_cx], eax
        mov eax, [edi + PRISM_WIN_Y]
        mov [.pc_cy], eax
        mov eax, [edi + PRISM_WIN_W]
        mov [.pc_cw], eax
        mov eax, [edi + PRISM_WIN_H]
        mov [.pc_ch], eax

        mov eax, [.pc_cx]
        dec eax
        mov [.pc_ox], eax
        mov eax, [.pc_cy]
        sub eax, PRISM_TITLE_H + 1
        mov [.pc_oy], eax

        mov eax, [.pc_ox]
        mov ebx, [.pc_oy]
        mov ecx, [.pc_cw]
        add ecx, 2
        mov edx, [.pc_ch]
        add edx, PRISM_TITLE_H + 2
        mov esi, PRISM_BORDER_COLOUR
        call gfx_fill

        mov eax, [.pc_ox]
        inc eax
        mov ebx, [.pc_oy]
        inc ebx
        mov ecx, [.pc_cw]
        mov edx, PRISM_TITLE_H
        mov esi, PRISM_TITLE_COLOUR
        call gfx_fill

        mov eax, [.pc_ox]
        add eax, [.pc_cw]
        dec eax
        mov [prism_txt_x1], eax
        mov eax, [.pc_oy]
        add eax, PRISM_TITLE_H + 1
        mov [prism_txt_y1], eax
        mov eax, [vbe_shadow_buf]
        mov ebx, [vbe_pitch]
        mov ecx, [.pc_ox]
        add ecx, 4
        mov edx, [.pc_oy]
        add edx, 2
        mov esi, [.pc_rec]
        add esi, PRISM_WIN_TITLE
        mov edi, PRISM_TITLE_TEXT_COLOUR
        call prism_text_render

        mov eax, [.pc_rec]
        mov ebx, [eax + PRISM_WIN_W]
        mov eax, [eax + PRISM_WIN_BUF]
        mov ecx, [.pc_cx]
        mov edx, [.pc_cy]
        mov esi, [.pc_cw]
        mov edi, [.pc_ch]
        shl edi, 16
        or esi, edi
        mov edi, -1
        call gfx_blit
.next_win:
        inc ebp
        jmp .win_loop
.windows_done:
        cmp byte [mouse_present], 0
        je .done
        mov eax, [mouse_x]
        mov ebx, [mouse_y]
        cmp eax, 4
        jae .mx_low_ok
        mov eax, 4
.mx_low_ok:
        mov ecx, [vbe_width]
        sub ecx, 5
        cmp eax, ecx
        jbe .mx_high_ok
        mov eax, ecx
.mx_high_ok:
        cmp ebx, 4
        jae .my_low_ok
        mov ebx, 4
.my_low_ok:
        mov ecx, [vbe_height]
        sub ecx, 5
        cmp ebx, ecx
        jbe .my_high_ok
        mov ebx, ecx
.my_high_ok:
        mov [.pc_mx], eax
        mov [.pc_my], ebx

        mov eax, [.pc_mx]
        sub eax, 4
        mov ebx, [.pc_my]
        mov ecx, 9
        mov edx, 1
        mov esi, PRISM_POINTER_SHADOW
        call gfx_fill
        mov eax, [.pc_mx]
        mov ebx, [.pc_my]
        sub ebx, 4
        mov ecx, 1
        mov edx, 9
        mov esi, PRISM_POINTER_SHADOW
        call gfx_fill
        mov eax, [.pc_mx]
        sub eax, 3
        mov ebx, [.pc_my]
        mov ecx, 7
        mov edx, 1
        mov esi, PRISM_POINTER_COLOUR
        call gfx_fill
        mov eax, [.pc_mx]
        mov ebx, [.pc_my]
        sub ebx, 3
        mov ecx, 1
        mov edx, 7
        mov esi, PRISM_POINTER_COLOUR
        call gfx_fill
.done:
        popad
        ret
.pc_rec: dd 0
.pc_cx:  dd 0
.pc_cy:  dd 0
.pc_cw:  dd 0
.pc_ch:  dd 0
.pc_ox:  dd 0
.pc_oy:  dd 0
.pc_mx:  dd 0
.pc_my:  dd 0

;-----------------------------------------------------------------------
; prism_present - copy the shadow buffer to the linear framebuffer
;-----------------------------------------------------------------------
prism_present:
        pushad
        mov dword [vbe_dirty_x0], 0
        mov dword [vbe_dirty_y0], 0
        mov eax, [vbe_width]
        mov [vbe_dirty_x1], eax
        mov eax, [vbe_height]
        mov [vbe_dirty_y1], eax
        call vbe_dirty_present
        popad
        ret

;-----------------------------------------------------------------------
; prism_text_render - draw a NUL-terminated string with the saved VGA font
;   In : EAX = destination pixel buffer (32-bpp dwords), EBX = pitch in bytes,
;        ECX = x, EDX = y, ESI = string, EDI = colour
;   The caller sets prism_txt_x1/prism_txt_y1 to the clip bounds.
;-----------------------------------------------------------------------
prism_text_render:
        pushad
        mov [.tr_base], eax
        mov [.tr_pitch], ebx
        mov [.tr_x], ecx
        mov [.tr_y], edx
        mov [.tr_str], esi
        mov eax, edi
        and eax, 0x00FFFFFF
        mov [.tr_col], eax
        mov dword [.tr_chars], PRISM_MAX_TEXT
.tr_char:
        cmp dword [.tr_chars], 0
        jle .tr_done
        dec dword [.tr_chars]
        mov esi, [.tr_str]
        movzx eax, byte [esi]
        test al, al
        jz .tr_done
        inc dword [.tr_str]
        cmp al, 32
        jae .tr_glyph_ok
        mov al, ' '
.tr_glyph_ok:
        movzx eax, al
        shl eax, 5
        add eax, vbe_font_save_buf
        mov [.tr_glyph], eax
        xor ebx, ebx
.tr_row:
        cmp ebx, 16
        jge .tr_next_char
        mov eax, [.tr_y]
        add eax, ebx
        cmp eax, [prism_txt_y1]
        jge .tr_next_char
        mov edx, [.tr_glyph]
        movzx ecx, byte [edx + ebx]
        imul eax, [.tr_pitch]
        add eax, [.tr_base]
        mov [.tr_rowptr], eax
        xor edx, edx
.tr_bit:
        cmp edx, 8
        jge .tr_next_row
        test ecx, 0x80
        jz .tr_skip_px
        mov eax, [.tr_x]
        add eax, edx
        cmp eax, [prism_txt_x1]
        jae .tr_skip_px
        mov esi, eax
        shl esi, 2
        add esi, [.tr_rowptr]
        mov edi, [.tr_col]
        mov [esi], edi
.tr_skip_px:
        shl ecx, 1
        inc edx
        jmp .tr_bit
.tr_next_row:
        inc ebx
        jmp .tr_row
.tr_next_char:
        add dword [.tr_x], 8
        jmp .tr_char
.tr_done:
        popad
        ret
.tr_base:  dd 0
.tr_pitch: dd 0
.tr_x:     dd 0
.tr_y:     dd 0
.tr_str:   dd 0
.tr_col:   dd 0
.tr_chars: dd 0
.tr_glyph: dd 0
.tr_rowptr: dd 0

;-----------------------------------------------------------------------
; prism_copy_title - copy a bounded title from a user pointer
;   In : EDI = destination (PRISM_TITLE_BUF bytes), EAX = user pointer or 0
;   Out: CF clear on success, CF set when the pointer is refused
;-----------------------------------------------------------------------
prism_copy_title:
        pushad
        mov [.ct_dst], edi
        mov [.ct_ptr], eax
        mov ecx, PRISM_TITLE_BUF / 4
        xor eax, eax
        cld
        rep stosd
        mov eax, [.ct_ptr]
        test eax, eax
        jz .ct_ok
        xor ebp, ebp
.ct_loop:
        cmp ebp, PRISM_MAX_TITLE
        jae .ct_ok
        mov eax, [.ct_ptr]
        add eax, ebp
        call user_ptr_ok
        jc .ct_bad
        mov eax, [.ct_ptr]
        movzx eax, byte [eax + ebp]
        test eax, eax
        jz .ct_ok
        mov edi, [.ct_dst]
        mov [edi + ebp], al
        inc ebp
        jmp .ct_loop
.ct_ok:
        popad
        clc
        ret
.ct_bad:
        popad
        stc
        ret
.ct_dst: dd 0
.ct_ptr: dd 0

;-----------------------------------------------------------------------
; prism_clear_window_table - zero every record and the counters
;-----------------------------------------------------------------------
prism_clear_window_table:
        pushad
        mov edi, prism_windows
        mov ecx, (PRISM_MAX_WINDOWS * PRISM_WIN_SIZE) / 4
        xor eax, eax
        cld
        rep stosd
        mov dword [prism_window_count], 0
        mov dword [prism_window_pages], 0
        popad
        ret

;-----------------------------------------------------------------------
; prism_session_teardown - free every window and clear the session state
;   Does not touch the display mode; the caller or the shell exit does that.
;-----------------------------------------------------------------------
prism_session_teardown:
        pushad
        xor ebp, ebp
.st_loop:
        cmp ebp, PRISM_MAX_WINDOWS
        jge .st_clear
        mov eax, ebp
        imul eax, PRISM_WIN_SIZE
        lea edi, [prism_windows + eax]
        test dword [edi + PRISM_WIN_FLAGS], PRISM_WIN_ACTIVE
        jz .st_next
        mov eax, [edi + PRISM_WIN_BUF]
        mov ecx, [edi + PRISM_WIN_PAGES]
        test eax, eax
        jz .st_zero
        test ecx, ecx
        jz .st_zero
        call pmm_free_pages
.st_zero:
        mov eax, ebp
        imul eax, PRISM_WIN_SIZE
        lea edi, [prism_windows + eax]
        mov ecx, PRISM_WIN_SIZE / 4
        xor eax, eax
        cld
        rep stosd
.st_next:
        inc ebp
        jmp .st_loop
.st_clear:
        call prism_clear_window_table
        mov byte [prism_active], 0
        mov dword [prism_owner], 0
        mov dword [prism_width], 0
        mov dword [prism_height], 0
        mov dword [prism_bpp], 0
        mov dword [prism_frame_count], 0
        popad
        ret

;-----------------------------------------------------------------------
; prism_reap_windows - free windows owned by one process
;   In : EAX = owner pid
;-----------------------------------------------------------------------
prism_reap_windows:
        pushad
        mov [.rw_pid], eax
        cmp byte [prism_active], 0
        je .done
        xor ebp, ebp
.rw_loop:
        cmp ebp, PRISM_MAX_WINDOWS
        jge .done
        mov eax, ebp
        imul eax, PRISM_WIN_SIZE
        lea edi, [prism_windows + eax]
        test dword [edi + PRISM_WIN_FLAGS], PRISM_WIN_ACTIVE
        jz .rw_next
        mov eax, [edi + PRISM_WIN_OWNER]
        cmp eax, [.rw_pid]
        jne .rw_next
        mov eax, [edi + PRISM_WIN_BUF]
        mov ecx, [edi + PRISM_WIN_PAGES]
        test eax, eax
        jz .rw_zero
        test ecx, ecx
        jz .rw_zero
        call pmm_free_pages
.rw_zero:
        mov eax, ebp
        imul eax, PRISM_WIN_SIZE
        lea edi, [prism_windows + eax]
        mov ecx, [edi + PRISM_WIN_PAGES]
        sub [prism_window_pages], ecx
        dec dword [prism_window_count]
        mov ecx, PRISM_WIN_SIZE / 4
        xor eax, eax
        cld
        rep stosd
.rw_next:
        inc ebp
        jmp .rw_loop
.done:
        popad
        ret
.rw_pid: dd 0

;-----------------------------------------------------------------------
; prism_task_exit - remove a dying task's Prism resources
;   In : EAX = task group id (caller passes TCB_TGID)
;
; A client that dies without destroying its window gives it up here. When the
; session owner dies the whole session is torn down and the display returns
; to text mode, so a crashed or killed host never leaves the machine in VBE.
;-----------------------------------------------------------------------
prism_task_exit:
        pushad
        mov edi, prism_lock
        call spin_lock
        mov eax, [esp + 28]             ; caller's pid, preserved by pushad
        mov [.te_pid], eax
        cmp byte [prism_active], 0
        je .done
        cmp eax, [prism_owner]
        jne .te_reap
        call prism_session_teardown
        cmp byte [vbe_active], 0
        je .done
        call vbe_restore_text
        call vga_init
        jmp .done
.te_reap:
        mov eax, [.te_pid]
        call prism_reap_windows
.done:
        mov edi, prism_lock
        call spin_unlock
        popad
        ret
.te_pid: dd 0

;-----------------------------------------------------------------------
; prism_abort_session_if_any - safety net for the shell's exit path
;
; A foreground host leaves through sys_exit -> sched_exit_task, which has
; already called prism_task_exit. This catches any path where the shell is
; re-entered with a session still marked active.
;-----------------------------------------------------------------------
prism_abort_session_if_any:
        pushad
        mov edi, prism_lock
        call spin_lock
        cmp byte [prism_active], 0
        je .done
        call prism_session_teardown
.done:
        mov edi, prism_lock
        call spin_unlock
        popad
        ret

;-----------------------------------------------------------------------
; State
;-----------------------------------------------------------------------
prism_active:        db 0
                     db 0, 0, 0
prism_owner:         dd 0
prism_width:         dd 0
prism_height:        dd 0
prism_bpp:           dd 0
prism_window_count:  dd 0
prism_window_pages:  dd 0
prism_frame_count:   dd 0
prism_txt_x1:        dd 0
prism_txt_y1:        dd 0
prism_text_buf:      times (PRISM_MAX_TEXT + 1) db 0

prism_lock:
        dd 0                    ; LK_LOCKED
        dd RANK_PRISM           ; LK_RANK
        dd 0                    ; LK_OWNER
        dd prism_lock_name      ; LK_NAME
prism_lock_name: db "prism", 0

prism_windows: times (PRISM_MAX_WINDOWS * PRISM_WIN_SIZE) db 0

%endif ; PRISM_INC

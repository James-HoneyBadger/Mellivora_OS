sys_tcgetattr:
        pushad
        cmp ebx, 3
        jge .tcga_notty
        mov eax, ecx
        call validate_user_ptr
        jc  .tcga_fail
        ; Initialise tty_termios shadow with cooked-mode defaults on first call
        cmp dword [tty_termios + 8], 0          ; c_cflag == 0 → not yet set
        jne .tcga_copy
        mov dword [tty_termios +  0], ICRNL
        mov dword [tty_termios +  4], 0
        mov dword [tty_termios +  8], B9600
        mov dword [tty_termios + 12], ICANON|ECHO|ECHOE|ECHOK|ISIG
        push edi
        push ecx
        lea edi, [tty_termios + 16]
        xor eax, eax
        mov ecx, 20 / 4
        rep stosd
        pop ecx
        pop edi
        mov byte [tty_termios + 16 + 0],  3     ; VINTR (^C)
        mov byte [tty_termios + 16 + 1],  28    ; VQUIT (^\)
        mov byte [tty_termios + 16 + 4],  4     ; VEOF
        mov byte [tty_termios + 16 + 6],  17    ; VSTART (^Q)
        mov byte [tty_termios + 16 + 7],  19    ; VSTOP (^S)
        mov byte [tty_termios + 16 + 8],  8     ; VERASE (BS)
        mov byte [tty_termios + 16 + 10], 26    ; VSUSP (^Z)
        mov byte [tty_termios + 16 + 11], 1     ; VMIN
.tcga_copy:
        ; Return current tty_termios shadow to caller
        push esi
        push edi
        push ecx
        mov esi, tty_termios
        mov edi, ecx            ; ECX = termios* (still live from argument)
        mov ecx, 36 / 4        ; 9 dwords
        rep movsd
        pop ecx
        pop edi
        pop esi
        mov dword [esp + 28], 0
        popad
        iretd
.tcga_notty:
.tcga_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_tcsetattr (178) — set terminal attributes
;   In : EBX=fd ECX=optional_action EDX=termios*
;   Out: EAX = 0 / -1
; Accepted for fd 0-2 (TTY). Stored in a global tty_termios for later
; tcgetattr queries.
;-----------------------------------------------------------------------
sys_tcsetattr:
        pushad
        cmp ebx, 3
        jge .tcseta_notty
        mov eax, edx
        call validate_user_ptr
        jc  .tcseta_fail
        ; Copy into tty_termios shadow
        push esi
        push edi
        mov esi, edx
        mov edi, tty_termios
        mov ecx, 36 / 4
        rep movsd
        pop edi
        pop esi
        mov dword [esp + 28], 0
        popad
        iretd
.tcseta_notty:
.tcseta_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_tcdrain (179) — wait until all output transmitted (no-op)
; sys_tcflush (180) — flush terminal input/output queues (no-op)
;   Out: EAX = 0 for fd 0-2, -1 otherwise
;-----------------------------------------------------------------------
sys_tcdrain:
sys_tcflush:
        pushad
        cmp ebx, 3
        jge .tcdf_fail
        mov dword [esp + 28], 0
        popad
        iretd
.tcdf_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_geterrno (181) — get per-task errno
;   In : (none)
;   Out: EAX = errno value (0 if shell or no task)
;-----------------------------------------------------------------------
sys_geterrno:
        pushad
        call sched_get_current_task
        test eax, eax
        jz .sge_zero
        mov eax, [eax + TCB_ERRNO]
        mov [esp + 28], eax
        popad
        iretd
.sge_zero:
        mov dword [esp + 28], 0
        popad
        iretd


sys_dup:
        ; SYS_DUP (116): EBX = descriptor -> EAX = a new one, or -1
        ; Descriptors a program holds come from SYS_OPEN, which returns a VFD;
        ; the legacy fd table is a different namespace, so this has to work on
        ; the VFD table or it duplicates a slot the program never held.
        push esi
        push edi
        call vfs_dup
        pop edi
        pop esi
        iretd

;-----------------------------------------------------------------------
; SYS_DUP2 (117): EBX = source, ECX = destination → EAX = destination or -1
;-----------------------------------------------------------------------
sys_dup2:
        push esi
        push edi
        call vfs_dup2
        pop edi
        pop esi
        iretd

;-----------------------------------------------------------------------
; sys_fcntl (118) — file control operations
;   In : EBX = fd, ECX = cmd, EDX = arg
;   Out: EAX = result or -1
; Supported cmds: F_GETFL=3, F_SETFL=4, F_DUPFD=0
;-----------------------------------------------------------------------
F_DUPFD equ 0
F_GETFL equ 3
F_SETFL equ 4

sys_fcntl:
        pushad
        ; Validate fd bounds
        cmp ebx, FD_MAX
        jge .fcntl_badf
        cmp ebx, 0
        jl .fcntl_badf
        cmp ecx, F_GETFL
        je .fcntl_getfl
        cmp ecx, F_SETFL
        je .fcntl_setfl
        cmp ecx, F_DUPFD
        je .fcntl_dupfd
        ; Unknown command — return -EINVAL
        mov dword [esp + 28], -1
        popad
        iretd
.fcntl_badf:
        mov dword [esp + 28], -1
        popad
        iretd
.fcntl_getfl:
        mov esi, fd_table
        mov eax, ebx
        imul eax, FD_ENTRY_SIZE
        add esi, eax
        ; Check fd is open
        cmp dword [esi + 0], FD_FLAG_CLOSED
        je .fcntl_badf
        mov eax, [esi + 0]
        mov [esp + 28], eax
        popad
        iretd
.fcntl_setfl:
        mov esi, fd_table
        mov eax, ebx
        imul eax, FD_ENTRY_SIZE
        add esi, eax
        ; Check fd is open
        cmp dword [esi + 0], FD_FLAG_CLOSED
        je .fcntl_badf
        ; Allow setting O_NONBLOCK (bit 11 / 0x800) and O_APPEND (bit 10)
        and edx, 0xC00
        and dword [esi + 0], ~0xC00
        or  dword [esi + 0], edx
        mov dword [esp + 28], 0
        popad
        iretd
.fcntl_dupfd:
        ; EBX=fd, EDX=min_fd — find free fd >= min_fd
        push ebx
        mov ebx, ebx
        xor ecx, ecx
        mov edi, fd_table
.fdup_scan:
        cmp ecx, FD_MAX
        jge .fdup_fail
        cmp ecx, edx
        jl .fdup_next
        cmp dword [edi + 0], FD_FLAG_CLOSED
        je .fdup_use
.fdup_next:
        add edi, FD_ENTRY_SIZE
        inc ecx
        jmp .fdup_scan
.fdup_use:
        ; Copy source (original EBX) to slot ECX
        mov esi, fd_table
        pop eax                 ; original EBX
        imul eax, FD_ENTRY_SIZE
        add esi, eax
        push ecx
        mov ecx, FD_ENTRY_SIZE / 4
        rep movsd
        pop ecx
        mov [esp + 28], ecx
        popad
        iretd
.fdup_fail:
        pop ebx
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_ioctl (119) — device control
;   In : EBX = fd, ECX = request, EDX = arg
;   Out: EAX = 0 or -1
; Dispatches to tty/audio/net device handlers as needed.
;-----------------------------------------------------------------------
TIOCGWINSZ  equ 0x5413        ; get terminal window size
TIOCSWINSZ  equ 0x5414        ; set terminal window size

sys_ioctl:
        pushad
        ; Check if it is a TTY request
        cmp ecx, TIOCGWINSZ
        je .ioctl_gwinsz
        cmp ecx, TIOCSWINSZ
        je .ioctl_swinsz
        ; Unknown ioctl — return -ENOTTY
        mov dword [esp + 28], -1
        popad
        iretd
.ioctl_gwinsz:
        ; Validate user pointer EDX before writing
        mov eax, edx
        call validate_user_ptr
        jc .ioctl_efault
        ; winsize: ws_row(word), ws_col(word), ws_xpixel(word), ws_ypixel(word)
        ; Use VBE/text mode dimensions
        mov edi, edx
        mov word [edi + 0], 25      ; rows (text mode)
        mov word [edi + 2], 80      ; cols
        mov word [edi + 4], 0
        mov word [edi + 6], 0
        mov dword [esp + 28], 0
        popad
        iretd
.ioctl_swinsz:
        mov dword [esp + 28], 0     ; silently accept
        popad
        iretd
.ioctl_efault:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_mmap (120) — map memory (simplified: anonymous only)
;   In : EBX = addr (hint, 0=any), ECX = len, EDX = prot, ESI = flags
;   Out: EAX = mapped address, or -1
;-----------------------------------------------------------------------
; SYS_MMAP / SYS_MUNMAP / SYS_MPROTECT are implemented in kernel/vm.inc,
; which owns the per-process vm_area table and the demand-zone mappings.

;-----------------------------------------------------------------------
; sys_select (123) — synchronous I/O multiplexing
;   In : EBX = nfds, ECX = readfds*, EDX = writefds*, ESI = exceptfds*, EDI = timeout*
;   Out: EAX = number of ready fds, 0 = timeout, -1 = error
; v10: minimal implementation — polls each set FD once (no sleep)
;-----------------------------------------------------------------------
sys_select:
        ; All four pointers are caller buffers; validate them before the first
        ; bit test reads one.
        pushad
        mov [.sel_rfds], ecx
        mov [.sel_wfds], edx
        mov [.sel_efds], esi
        mov [.sel_tv], edi
        test ecx, ecx
        jz .sel_chk_w
        mov eax, ecx
        mov ecx, 4                  ; one dword covers FD_MAX (8) fds
        call user_range_ok
        jc .sel_bad
.sel_chk_w:
        mov ecx, [.sel_wfds]
        test ecx, ecx
        jz .sel_chk_e
        mov eax, ecx
        mov ecx, 4                  ; one dword covers FD_MAX (8) fds
        call user_range_ok
        jc .sel_bad
.sel_chk_e:
        mov ecx, [.sel_efds]
        test ecx, ecx
        jz .sel_chk_tv
        mov eax, ecx
        mov ecx, 4                  ; one dword covers FD_MAX (8) fds
        call user_range_ok
        jc .sel_bad
.sel_chk_tv:
        mov ecx, [.sel_tv]
        test ecx, ecx
        jz .sel_chk_done
        mov eax, ecx
        mov ecx, 8                  ; struct timeval
        call user_range_ok
        jc .sel_bad
.sel_chk_done:
        mov ecx, [.sel_rfds]
        mov edx, [.sel_wfds]
        mov esi, [.sel_efds]
        mov edi, [.sel_tv]
        xor eax, eax            ; ready count
        ; Iterate over read fd_set (64-bit mask for up to 64 fds)
        test ecx, ecx
        jz .sel_done
        xor ebx, ebx
.sel_rloop:
        cmp ebx, FD_MAX
        jge .sel_done
        ; Check bit ebx in the fd_set at [ecx]
        mov edi, ebx
        shr edi, 5              ; dword index
        mov esi, [ecx + edi * 4]
        mov edx, ebx
        and edx, 31
        shr esi, cl             ; test bit
        and esi, 1
        test esi, esi
        jz .sel_next
        ; Check if this fd has data ready (simplified: any open fd is "ready")
        push eax
        mov edi, fd_table
        push ebx
        imul ebx, FD_ENTRY_SIZE
        add edi, ebx
        pop ebx
        cmp dword [edi + 0], FD_FLAG_CLOSED
        je .sel_not_ready
        inc eax
        jmp .sel_next
.sel_not_ready:
        pop eax
.sel_next:
        inc ebx
        jmp .sel_rloop
.sel_done:
        mov [esp + 28], eax
        popad
        iretd
.sel_bad:
        mov dword [esp + 28], -1
        popad
        iretd
.sel_rfds: dd 0
.sel_wfds: dd 0
.sel_efds: dd 0
.sel_tv:   dd 0

;-----------------------------------------------------------------------
; sys_clock_gettime (124) — POSIX clock_gettime
;   In : EBX = clockid (CLOCK_REALTIME=0, CLOCK_MONOTONIC=1)
;        ECX = timespec* {tv_sec(4), tv_nsec(4)}
;   Out: EAX = 0
;-----------------------------------------------------------------------
CLOCK_REALTIME   equ 0
CLOCK_MONOTONIC  equ 1

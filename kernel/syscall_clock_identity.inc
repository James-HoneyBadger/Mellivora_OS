sys_clock_gettime:
        pushad
        ; Validate the user timespec (8 bytes) before writing to it.
        mov edx, ecx
        mov eax, ecx
        mov ecx, 8
        call user_range_ok
        jc .cgt_fail
        mov ecx, edx

        cmp ebx, CLOCK_MONOTONIC
        je .cgt_mono

        ; CLOCK_REALTIME: real wall-clock time from the RTC.
        call rtc_get_epoch
        mov [ecx + 0], eax              ; tv_sec
        mov dword [ecx + 4], 0          ; tv_nsec (RTC has 1s resolution)
        jmp .cgt_done

.cgt_mono:
        ; CLOCK_MONOTONIC: ticks since boot, never reset. (sched_tick is the
        ; scheduler quantum counter and resets every quantum, so it must not
        ; be used as a clock.)
        mov eax, [tick_count]
        xor edx, edx
        mov esi, 100
        div esi                         ; EAX = seconds, EDX = remainder ticks
        mov [ecx + 0], eax              ; tv_sec
        imul edx, 10000000              ; ticks * (1e9 / 100)
        mov [ecx + 4], edx              ; tv_nsec

.cgt_done:
        mov dword [esp + 28], 0
        popad
        iretd
.cgt_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_nanosleep (125) — sleep for (at least) specified duration
;   In : EBX = timespec* {tv_sec, tv_nsec}, ECX = rem* (unused)
;   Out: EAX = 0
;-----------------------------------------------------------------------
sys_nanosleep:
        ; Convert timespec at EBX to PIT ticks (100 Hz = 10 ms/tick)
        ; tv_sec  at [EBX+0], tv_nsec at [EBX+4]
        push esi
        push edx
        mov  eax, [ebx + 0]    ; tv_sec
        imul eax, 100          ; seconds → ticks (100 Hz)
        push eax               ; save sec_ticks
        xor  edx, edx
        mov  eax, [ebx + 4]    ; tv_nsec
        mov  esi, 10000000     ; 10 ms in ns = one tick
        div  esi               ; EAX = nsec / 10_000_000  (floor)
        pop  esi
        add  eax, esi          ; total ticks = sec_ticks + nsec_ticks
        pop  edx
        pop  esi
        ; Forward to sys_sleep with EBX = tick count
        ; sys_sleep handles both the scheduler-sleep path and the HLT fallback,
        ; and terminates with iretd returning EAX = 0.
        mov  ebx, eax
        jmp  sys_sleep

;-----------------------------------------------------------------------
; sys_gettimeofday (126)
;   In : EBX = timeval* {tv_sec(4), tv_usec(4)}, ECX = tz* (ignored)
;   Out: EAX = 0
;-----------------------------------------------------------------------
sys_gettimeofday:
        pushad
        ; Validate the user timeval (8 bytes) before writing to it.
        mov edx, ebx
        mov eax, ebx
        mov ecx, 8
        call user_range_ok
        jc .gtod_fail
        mov ebx, edx

        call rtc_get_epoch
        mov [ebx + 0], eax              ; tv_sec
        mov dword [ebx + 4], 0          ; tv_usec
        mov dword [esp + 28], 0
        popad
        iretd
.gtod_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_getuid / sys_getgid / sys_geteuid / sys_getegid (127-130)
; Returns UID/GID stored in the running task's TCB.
; Shell context (no task): returns 0 (root).
;-----------------------------------------------------------------------
sys_getuid:
sys_geteuid:
        pushad
        call sched_get_current_task  ; EAX = TCB ptr or 0
        test eax, eax
        jz .getuid_root
        mov eax, [eax + TCB_UID]
        mov [esp + 28], eax
        popad
        iretd
.getuid_root:
        mov dword [esp + 28], 0
        popad
        iretd

sys_getgid:
sys_getegid:
        pushad
        call sched_get_current_task
        test eax, eax
        jz .getgid_root
        mov eax, [eax + TCB_GID]
        mov [esp + 28], eax
        popad
        iretd
.getgid_root:
        mov dword [esp + 28], 0
        popad
        iretd

;-----------------------------------------------------------------------
; sys_setuid / sys_setgid (128-130)
;   EBX = new UID (setuid) or new GID (setgid)
;   Rules: root (UID=0) may set any value; non-root may only set own ID.
;   Returns 0 on success, -1 (EPERM) on permission denied.
;-----------------------------------------------------------------------
sys_setuid:
        pushad
        call sched_get_current_task
        test eax, eax
        jz .suid_ok             ; shell = root, always ok
        ; Check current UID
        cmp dword [eax + TCB_UID], 0
        je .suid_apply          ; root: allow any value
        ; Non-root: only allow setting to own UID
        cmp ebx, [eax + TCB_UID]
        jne .suid_eperm
.suid_apply:
        ; POSIX setuid() moves the effective ID too, and every access check
        ; reads TCB_EUID: setting only the real ID left a process that had
        ; dropped its privileges still passing permission checks as root.
        mov [eax + TCB_UID], ebx
        mov [eax + TCB_EUID], ebx
.suid_ok:
        mov dword [esp + 28], 0
        popad
        iretd
.suid_eperm:
        mov dword [esp + 28], -1
        popad
        iretd

sys_setgid:
        pushad
        call sched_get_current_task
        test eax, eax
        jz .sgid_ok
        cmp dword [eax + TCB_UID], 0  ; root check via UID
        je .sgid_apply
        cmp ebx, [eax + TCB_GID]
        jne .sgid_eperm
.sgid_apply:
        mov [eax + TCB_GID], ebx
        mov [eax + TCB_EGID], ebx      ; see sys_setuid: access checks use the
                                       ; effective ID
.sgid_ok:
        mov dword [esp + 28], 0
        popad
        iretd
.sgid_eperm:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_access (133) — check file accessibility
;   In : EBX = path*, ECX = mode (F_OK=0, R_OK=4, W_OK=2, X_OK=1)
;   Out: EAX = 0 allowed, -1 denied / not found
;-----------------------------------------------------------------------
F_OK    equ 0
R_OK    equ 4
W_OK    equ 2
X_OK    equ 1

sys_access:
        pushad
        mov eax, ebx
        call validate_user_ptr
        jc .access_fail
        ; A path on another mount is not HBFS's to answer for. This used to ask
        ; HBFS only, so every access() to a /tmp file - a name that exists - came
        ; back EACCES. Ask the backend whether it holds the name, and let the
        ; mount's own rules decide the rest: tmpfs keeps no mode bits, so its
        ; files are open to the tasks that can name them.
        mov  ebx, [esp + 16]            ; EBX = the original path
        call vfs_route
        test eax, eax
        jz   .access_hbfs
        cmp  byte [eax + VFS_MT_TYPE], VFS_FS_HBFS
        je   .access_hbfs
        mov  edi, eax                   ; EDI = mount entry
        mov  ebx, [esp + 16]
        mov  ecx, access_stat_buf
        call [edi + VFS_MT_STAT]        ; EAX = 0 or -1
        test eax, eax
        js   .access_fail
        mov  dword [esp + 28], 0
        popad
        iretd
.access_hbfs:
        mov  ebx, [esp + 16]            ; hbfs_find_entry expects EBX = path
        ; Load root directory into hbfs_dir_buf (required before hbfs_find_entry)
        call hbfs_load_root_dir
        ; Check existence via HBFS
        call hbfs_find_entry    ; EBX=path -> EAX=index or -1; EDI=entry ptr
        cmp eax, -1
        je .access_fail
        ; F_OK (mode=0): existence check only
        mov ecx, [esp + 24]     ; original ECX = POSIX mode arg (R_OK=4,W_OK=2,X_OK=1)
        test ecx, ecx
        jz .access_ok
        ; Map POSIX access bits to HBFS_ACC bits (identical values: R=4, W=2, X=1)
        mov ebx, ecx            ; EBX = requested access bits
        ; Get caller UID/GID from the running task's TCB
        push edi                ; preserve entry pointer across sched call
        call sched_get_current_task  ; EAX = TCB ptr or 0 (shell/kernel context)
        xor ecx, ecx
        xor edx, edx
        test eax, eax
        jz .access_chk
        mov ecx, [eax + TCB_UID]
        mov edx, [eax + TCB_GID]
.access_chk:
        pop edi                 ; restore entry pointer
        call hbfs_check_access  ; EDI=entry, EBX=acc, ECX=uid, EDX=gid -> EAX=0/-1
        test eax, eax
        jnz .access_fail
.access_ok:
        mov dword [esp + 28], 0
        popad
        iretd
.access_fail:
        mov dword [esp + 28], -1
        popad
        iretd

access_stat_buf: times 12 db 0          ; access(): the backend's stat lands here

;-----------------------------------------------------------------------
; sys_pipe2 (134) — create a pipe with optional flags
;   In : EBX = pipefd[2] (two dwords to fill with read/write fds)
;        ECX = flags (O_NONBLOCK, O_CLOEXEC — currently ignored)
;   Out: EAX = 0 or -1
; Delegates to the existing kernel pipe primitives.
;-----------------------------------------------------------------------
sys_pipe2:
        ; SYS_PIPE2 (134): EBX = pipefd[2], ECX = flags -> EAX = 0 or -1
        ;
        ; Refused, and it used to do worse than refuse. It allocated a pipe id
        ; and two VFDs, stored the id with bit 31 set in VFD_REAL_FD, and typed
        ; both descriptors VFS_FS_HBFS - so the first read or write reached the
        ; HBFS backend with a file descriptor it had never seen, and the process
        ; died inside the kernel's own file code. Nothing in the VFS reads or
        ; writes a pipe: the descriptor path needs read, write, close and the
        ; wake-on-block handoff over ipc_pipe_*, and that is the work this call
        ; is waiting for. A refusal a program can see is worth more than a
        ; descriptor that faults on use.
        pushad
        mov dword [esp + 28], -1
        popad
        iretd

; Flag constants (O_RDONLY / O_WRONLY / O_NONBLOCK)
O_RDONLY    equ 0
O_WRONLY    equ 1
O_NONBLOCK  equ 0x800

;=======================================================================
; Burrows Desktop 2.0 compositor surface syscalls (135-139)
; See kernel/ipc.inc for the surface table and compositor dispatch.
;=======================================================================

; Reserved desktop ABI slots: never renumber existing calls.
sys_gui:
sys_surface_create:
sys_surface_commit:
sys_surface_destroy:
sys_surface_move:
sys_surface_resize:
        mov eax, -1
        iretd

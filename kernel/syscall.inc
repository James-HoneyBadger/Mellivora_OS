;=======================================================================
; SYSCALL HANDLER (INT 0x80)
;
; EAX = syscall number
; Arguments in EBX, ECX, EDX, ESI, EDI
; Return value in EAX
;
; v3.0: O(1) jump-table dispatch replaces linear if-then-else chain.
;       Table holds 128 entries (room for future syscalls).
;=======================================================================

; Table capacity. Must be > the highest syscall number and is used to size the
; dispatch table below. Raised 256 -> 512 because the POSIX conformance work
; needs well over the 73 slots that were left free at 183 used. Cost is one
; dword per slot (512 * 4 = 2 KB).
SYSCALL_MAX     equ 512

; --- EFLAGS bits a user-mode thread may set via SYS_SIGRETURN --------------
; CF|PF|AF|ZF|SF|TF|IF|DF|OF|AC|ID plus reserved bit 1.  Deliberately excludes
; IOPL (12-13), NT (14), RF (16), VM (17) and VIF/VIP (19-20): the value comes
; from a user-writable signal frame, so restoring it unmasked let a signal
; handler return to ring 3 with IOPL=3 (unrestricted in/out) or in v86 mode.
EFLAGS_USER_MASK equ 0x00240FD7

; --- Phase 1.2 v9.0: user pointer validation --------------------------------
; A user pointer is valid when the calling task can actually reach it:
;
;   [PROGRAM_BASE, USER_PTR_MAX)   the program window, and everything the boot
;                                  map already covers
;   a mapped vm area               an mmap, a shared file mapping - or an HBX
;                                  image mapped at its randomised base, which
;                                  is why the area check exists: an image above
;                                  the RAM ceiling has to be able to pass its
;                                  own strings and buffers to a syscall
;
; Anything else is refused rather than dereferenced in ring 0, where an
; unmapped address is a kernel fault and not a bad argument.
;
;   PROGRAM_BASE  = 0x00500000  rejects NULL, real-mode IVT/BDA, kernel image
;   USER_PTR_MAX  = 0x20000000  512 MB — the highest address the boot map covers
USER_PTR_MAX    equ 0x20000000

; user_ptr_ok - may a ring-3 caller hand the kernel this address?
;   In : EAX = address
;   Out: CF=0 valid, CF=1 invalid; all GPRs preserved (only EFLAGS changes).
user_ptr_ok:
        push ebx
        push eax
        cmp eax, PROGRAM_BASE
        jb .upo_bad
        cmp eax, USER_PTR_MAX
        jb .upo_ok
        mov ebx, eax
        call vm_find_area               ; a mapping this task owns
        test eax, eax
        jz .upo_bad
.upo_ok:
        pop eax
        pop ebx
        clc
        ret
.upo_bad:
        pop eax
        pop ebx
        stc
        ret

; validate_user_ptr - sanity-check a single user pointer.
;   In : EAX = pointer
;   Out: CF=0 valid, CF=1 invalid; all GPRs preserved (only EFLAGS changes).
validate_user_ptr:
        ; A ring-0 caller (the shell) legitimately passes pointers to its own
        ; buffers, which live in the kernel image below PROGRAM_BASE. Only a
        ; ring-3 caller has to be checked. syscall_ring is set from the caller's
        ; CS at the single INT 0x80 entry point.
        cmp byte [syscall_ring], 0
        je  .vup_ok
        jmp user_ptr_ok
.vup_ok:
        clc
        ret

; user_range_ok - validate a whole user buffer, not just its base.
;   In : EAX = pointer, ECX = length in bytes
;   Out: CF=0 valid, CF=1 invalid; all GPRs preserved.
;
; validate_user_ptr only checks the base, so 'buf + len' can still run off the
; end of the user area or wrap around 2^32 — which is how a length-checked copy
; ends up touching kernel memory. A zero-length range is valid.
user_range_ok:
        cmp byte [syscall_ring], 0
        je  .uro_ok
        push ebx
        push esi
        push edx
        test ecx, ecx
        jz   .uro_ok_pop                ; nothing to copy
        cmp  eax, PROGRAM_BASE
        jb   .uro_bad
        mov  edx, eax
        add  edx, ecx
        jc   .uro_bad                   ; end wrapped past 2^32
        cmp  eax, USER_PTR_MAX
        jae  .uro_area
        cmp  edx, USER_PTR_MAX
        jbe  .uro_ok_pop                ; end may equal the limit
        jmp  .uro_bad
.uro_area:
        ; Above the boot map: the whole range has to sit inside one mapping,
        ; or a length-checked copy runs off the end of it.
        mov  esi, eax
        mov  ebx, eax
        call vm_find_area
        test eax, eax
        jz   .uro_bad
        mov  eax, [eax + VMA_END]
        cmp  edx, eax
        ja   .uro_bad
.uro_ok_pop:
        pop  edx
        pop  esi
        pop  ebx
.uro_ok:
        clc
        ret
.uro_bad:
        pop  edx
        pop  esi
        pop  ebx
        stc
        ret

; copy_to_user - copy kernel memory to a validated ring-3 buffer
;   In : EDI = user destination, ESI = kernel source, ECX = length
;   Out: CF=0 copied; CF=1 invalid range (nothing copied).
;        ESI/EDI/ECX advance on success, like rep movsb.
copy_to_user:
        push eax
        mov eax, edi
        call user_range_ok
        jc .ctu_bad
        pop eax
        cld
        rep movsb
        clc
        ret
.ctu_bad:
        pop eax
        stc
        ret

; copy_from_user - copy a validated ring-3 buffer to kernel memory
;   In : ESI = user source, EDI = kernel destination, ECX = length
;   Out: CF=0 copied; CF=1 invalid range (nothing copied).
copy_from_user:
        push eax
        mov eax, esi
        call user_range_ok
        jc .cfu_bad
        pop eax
        cld
        rep movsb
        clc
        ret
.cfu_bad:
        pop eax
        stc
        ret

; copy_user_string - copy a NUL-terminated string out of ring 3 into a kernel
; buffer, bounded so a string that runs past the end of its mapping cannot make
; the kernel fault while scanning for the terminator.
;   In : EAX = user source, EDI = kernel destination, ECX = max bytes (incl NUL)
;   Out: CF=0 copied (destination NUL-terminated); CF=1 bad pointer or too long
;        (destination is left empty either way). EAX/ECX/EDX/ESI clobbered.
copy_user_string:
        push ebx
        push ecx
        push edx
        push esi
        mov esi, eax              ; source
        mov ebx, ecx              ; max bytes including the NUL
        cmp byte [syscall_ring], 0
        jne .csu_check
        ; Ring 0 (the shell) passes trusted kernel pointers: bound by max only.
        mov edx, ebx
        jmp .csu_loop
.csu_check:
        call user_ptr_ok          ; EAX preserved
        jc .csu_bad
        cmp eax, USER_PTR_MAX
        jae .csu_area
        ; Identity window: readable up to USER_PTR_MAX.
        mov edx, USER_PTR_MAX
        sub edx, eax
        jmp .csu_lim
.csu_area:
        ; Above the window: the string has to sit inside one VMA. vm_find_area
        ; takes the address in EBX, which still holds the max length here - pass
        ; the source (still in EAX after user_ptr_ok) instead, or the lookup
        ; probes address 1024 and finds nothing.
        mov ebx, eax
        call vm_find_area         ; EAX = area or 0
        test eax, eax
        jz .csu_bad
        mov edx, [eax + VMA_END]
        sub edx, esi
.csu_lim:
        ; bound = min(available bytes, max)
        cmp edx, ebx
        jbe .csu_loop
        mov edx, ebx
.csu_loop:
        xor ecx, ecx              ; copied so far
.csu_next:
        cmp ecx, edx
        jae .csu_long
        mov al, [esi + ecx]
        mov [edi + ecx], al
        test al, al
        jz .csu_ok
        inc ecx
        jmp .csu_next
.csu_ok:
        pop esi
        pop edx
        pop ecx
        pop ebx
        clc
        ret
.csu_long:
        ; Too long: leave the destination empty so a caller cannot act on a
        ; truncated command or string.
        mov byte [edi], 0
.csu_bad:
        mov byte [edi], 0
        pop esi
        pop edx
        pop ecx
        pop ebx
        stc
        ret

; errno_set - record a POSIX error for the calling context and return -1.
;   In : EAX = errno value (an E* constant from kernel.asm)
;   Out: EAX = -1
;
; Failure paths should use this instead of a bare `mov eax, -1`, so that a
; program can find out WHY the call failed via SYS_GETERRNO.  All registers are
; preserved except EAX/EFLAGS.
;
; Storage is per-TCB.  The write is guarded on the task actually being in the
; RUNNING state, because `task_current` still holds the index of the last task
; switched away from while the shell or a foreground program is executing —
; writing to that stale slot would corrupt an unrelated task's errno.
; A foreground program has no TCB at all (see cmd_exec_program), so errno_set is
; a no-op for it; SYS_GETERRNO returns 0 until the Phase 2 process model gives
; every user program a real task.
errno_set:
        push ecx
        push edi
        mov ecx, eax                    ; ECX = errno value
        mov edi, [task_current]
        cmp edi, MAX_TASKS
        jae .es_done                    ; no valid current task
        imul edi, TCB_SIZE
        add edi, task_table
        cmp dword [edi + TCB_STATE], TASK_RUNNING
        jne .es_done                    ; shell/foreground: no TCB to record into
        mov [edi + TCB_ERRNO], ecx
.es_done:
        pop edi
        pop ecx
        mov eax, -1
        ret

; Handler for INT 0x80
; Dispatches to the correct syscall handler based on EAX.
;---------------------------------------
syscall_handler:
        IRQ_FLAT_DATA_SEGS
        ; Record which ring called: [esp] = EIP, [esp+4] = CS. A ring-3 caller
        ; must keep its pointers inside the user window; the shell, which is
        ; ring-0 kernel code, passes kernel buffers and must not be rejected.
        push eax
        mov  eax, [esp + 8]             ; caller's CS (EIP sits at +4)
        and  eax, 3
        mov  [syscall_ring], al
        pop  eax


        ; Reject out-of-range syscall numbers. The compare must be UNSIGNED: a
        ; negative EAX (0x80000000..0xFFFFFFFF) would otherwise index
        ; syscall_table far below its base. It must also reject exactly
        ; SYSCALL_MAX — the table has SYSCALL_MAX entries (0..SYSCALL_MAX-1),
        ; so 'ja' let EAX==SYSCALL_MAX through and read one dword past the end.
        cmp eax, SYSCALL_MAX
        jae .syscall_bad

        ; Jump to the correct handler
        jmp [syscall_table + eax * 4]

.syscall_bad:
        mov eax, -1
        iretd

;---------------------------------------
; Syscall jump table — O(1) dispatch
; Index = syscall number, value = handler
; Unused slots point to .syscall_bad
;---------------------------------------
syscall_table:
        dd sys_exit             ;  0  SYS_EXIT
        dd sys_putchar          ;  1  SYS_PUTCHAR
        dd sys_getchar          ;  2  SYS_GETCHAR
        dd sys_print            ;  3  SYS_PRINT
        dd sys_read_key         ;  4  SYS_READ_KEY
        dd sys_open_fd          ;  5  SYS_OPEN
        dd sys_read_fd          ;  6  SYS_READ
        dd sys_write_fd         ;  7  SYS_WRITE
        dd sys_close_fd         ;  8  SYS_CLOSE
        dd sys_delete           ;  9  SYS_DELETE
        dd sys_seek_fd          ; 10  SYS_SEEK
        dd sys_stat             ; 11  SYS_STAT
        dd sys_mkdir            ; 12  SYS_MKDIR
        dd sys_readdir          ; 13  SYS_READDIR
        dd sys_setcursor        ; 14  SYS_SETCURSOR
        dd sys_gettime          ; 15  SYS_GETTIME
        dd sys_sleep            ; 16  SYS_SLEEP
        dd sys_clear            ; 17  SYS_CLEAR
        dd sys_setcolor         ; 18  SYS_SETCOLOR
        dd sys_malloc           ; 19  SYS_MALLOC
        dd sys_free             ; 20  SYS_FREE
        dd sys_exec_call        ; 21  SYS_EXEC
        dd sys_disk_read        ; 22  SYS_DISK_READ
        dd sys_sbrk             ; 23  SYS_SBRK
        dd sys_beep             ; 24  SYS_BEEP
        dd sys_date             ; 25  SYS_DATE
        dd sys_chdir            ; 26  SYS_CHDIR
        dd sys_getcwd           ; 27  SYS_GETCWD
        dd sys_serial           ; 28  SYS_SERIAL
        dd sys_getenv           ; 29  SYS_GETENV
        dd sys_fread            ; 30  SYS_FREAD
        dd sys_fwrite           ; 31  SYS_FWRITE
        dd sys_getargs          ; 32  SYS_GETARGS
        dd sys_serial_in        ; 33  SYS_SERIAL_IN
        dd sys_stdin_read       ; 34  SYS_STDIN_READ
        dd sys_yield            ; 35  SYS_YIELD
        dd sys_mouse            ; 36  SYS_MOUSE
        dd sys_framebuf         ; 37  SYS_FRAMEBUF
        dd sys_gui              ; 38  SYS_GUI
        dd sys_socket           ; 39  SYS_SOCKET
        dd sys_connect          ; 40  SYS_CONNECT
        dd sys_send             ; 41  SYS_SEND
        dd sys_recv             ; 42  SYS_RECV
        dd sys_bind             ; 43  SYS_BIND
        dd sys_listen           ; 44  SYS_LISTEN
        dd sys_accept           ; 45  SYS_ACCEPT
        dd sys_dns              ; 46  SYS_DNS
        dd sys_sockclose        ; 47  SYS_SOCKCLOSE
        dd sys_ping             ; 48  SYS_PING
        dd sys_setdate          ; 49  SYS_SETDATE
        dd sys_audio_play       ; 50  SYS_AUDIO_PLAY
        dd sys_audio_stop       ; 51  SYS_AUDIO_STOP
        dd sys_audio_status     ; 52  SYS_AUDIO_STATUS
        dd sys_kill             ; 53  SYS_KILL
        dd sys_getpid           ; 54  SYS_GETPID
        dd sys_clipboard_copy   ; 55  SYS_CLIPBOARD_COPY
        dd sys_clipboard_paste  ; 56  SYS_CLIPBOARD_PASTE
        dd sys_notify           ; 57  SYS_NOTIFY
        dd sys_file_open_dlg    ; 58  SYS_FILE_OPEN_DLG
        dd sys_file_save_dlg    ; 59  SYS_FILE_SAVE_DLG
        dd sys_pipe_create      ; 60  SYS_PIPE_CREATE
        dd sys_pipe_write       ; 61  SYS_PIPE_WRITE
        dd sys_pipe_read        ; 62  SYS_PIPE_READ
        dd sys_pipe_close       ; 63  SYS_PIPE_CLOSE
        dd sys_shmget           ; 64  SYS_SHMGET
        dd sys_shmaddr          ; 65  SYS_SHMADDR
        dd sys_proclist         ; 66  SYS_PROCLIST
        dd sys_meminfo          ; 67  SYS_MEMINFO
        ; v3.0 syscalls (v3 implementations with on-disk permission write)
        dd sys_chmod_v3         ; 68  SYS_CHMOD
        dd sys_chown_v3         ; 69  SYS_CHOWN
        dd sys_symlink          ; 70  SYS_SYMLINK
        dd sys_readlink         ; 71  SYS_READLINK
        ; v4.0 syscalls
        dd sys_setpriority      ; 72  SYS_SETPRIORITY
        dd sys_getpriority      ; 73  SYS_GETPRIORITY
        dd sys_signal           ; 74  SYS_SIGNAL
        dd sys_setpgid          ; 75  SYS_SETPGID
        dd sys_getpgid          ; 76  SYS_GETPGID
        dd sys_sigmask          ; 77  SYS_SIGMASK
        dd sys_taskname         ; 78  SYS_TASKNAME
        dd sys_realloc          ; 79  SYS_REALLOC
        dd sys_getenv_slot      ; 80  SYS_GETENV_SLOT
        dd sys_dmesg_write      ; 81  SYS_DMESG_WRITE
        dd sys_dmesg_read       ; 82  SYS_DMESG_READ
        dd sys_rename           ; 83  SYS_RENAME
        dd sys_rmdir            ; 84  SYS_RMDIR
        dd sys_truncate         ; 85  SYS_TRUNCATE
        dd sys_connect_nb       ; 86  SYS_CONNECT_NB
        dd sys_poll             ; 87  SYS_POLL
        ; v5.0 syscalls
        dd sys_sem_create       ; 88  SYS_SEM_CREATE
        dd sys_sem_wait         ; 89  SYS_SEM_WAIT
        dd sys_sem_post         ; 90  SYS_SEM_POST
        dd sys_sem_close        ; 91  SYS_SEM_CLOSE
        dd sys_waitpid          ; 92  SYS_WAITPID
        dd sys_getmtime         ; 93  SYS_GETMTIME
        dd sys_setmtime         ; 94  SYS_SETMTIME
        ; v8.0 graphics & I/O syscalls (95..101)
        dd sys_draw_line        ; 95  SYS_DRAW_LINE
        dd sys_draw_triangle    ; 96  SYS_DRAW_TRIANGLE
        dd sys_blit             ; 97  SYS_BLIT
        dd sys_dirty_present    ; 98  SYS_DIRTY_PRESENT
        dd sys_psf_load         ; 99  SYS_PSF_LOAD
        dd sys_psf_char         ; 100 SYS_PSF_CHAR
        dd sys_pci_find         ; 101 SYS_PCI_FIND
        dd sys_getppid          ; 102 SYS_GETPPID
        ; v9.0 syscalls
        dd sys_fork             ; 103 SYS_FORK
        dd sys_defrag           ; 104 SYS_DEFRAG           (HBFS v2)
        dd sys_tls_connect      ; 105 SYS_TLS_CONNECT      (stub)
        dd sys_audio_rec_start  ; 106 SYS_AUDIO_REC_START
        dd sys_audio_rec_read   ; 107 SYS_AUDIO_REC_READ
        dd sys_audio_rec_stop   ; 108 SYS_AUDIO_REC_STOP
        dd sys_audio_open       ; 109 SYS_AUDIO_OPEN
        dd sys_audio_write_chan ; 110 SYS_AUDIO_WRITE
        dd sys_audio_close_chan ; 111 SYS_AUDIO_CLOSE_CHAN
        dd sys_msgq_create      ; 112 SYS_MSGQ_CREATE
        dd sys_msgq_send        ; 113 SYS_MSGQ_SEND
        dd sys_msgq_recv        ; 114 SYS_MSGQ_RECV
        dd sys_msgq_close       ; 115 SYS_MSGQ_CLOSE
        ; --- v10.0 POSIX compatibility extensions (116..199) ---
        dd sys_dup              ; 116 SYS_DUP
        dd sys_dup2             ; 117 SYS_DUP2
        dd sys_fcntl            ; 118 SYS_FCNTL
        dd sys_ioctl            ; 119 SYS_IOCTL
        dd sys_mmap             ; 120 SYS_MMAP
        dd sys_munmap           ; 121 SYS_MUNMAP
        dd sys_mprotect         ; 122 SYS_MPROTECT
        dd sys_select           ; 123 SYS_SELECT
        dd sys_clock_gettime    ; 124 SYS_CLOCK_GETTIME
        dd sys_nanosleep        ; 125 SYS_NANOSLEEP
        dd sys_gettimeofday     ; 126 SYS_GETTIMEOFDAY
        dd sys_getuid           ; 127 SYS_GETUID
        dd sys_setuid           ; 128 SYS_SETUID
        dd sys_getgid           ; 129 SYS_GETGID
        dd sys_setgid           ; 130 SYS_SETGID
        dd sys_geteuid          ; 131 SYS_GETEUID
        dd sys_getegid          ; 132 SYS_GETEGID
        dd sys_access           ; 133 SYS_ACCESS
        dd sys_pipe2            ; 134 SYS_PIPE2
        ; --- v10.0 Burrows Desktop 2.0 compositor surface IPC ---
        dd sys_surface_create   ; 135 SYS_SURFACE_CREATE
        dd sys_surface_commit   ; 136 SYS_SURFACE_COMMIT
        dd sys_surface_destroy  ; 137 SYS_SURFACE_DESTROY
        dd sys_surface_move     ; 138 SYS_SURFACE_MOVE
        dd sys_surface_resize   ; 139 SYS_SURFACE_RESIZE
        dd sys_alarm            ; 140 SYS_ALARM
        ; --- v10.0 HBFS v3 extended attribute syscalls (141–142) ---
        dd sys_getxattr         ; 141 SYS_GETXATTR
        dd sys_setxattr         ; 142 SYS_SETXATTR
        ; --- v11.0 user-space signal delivery (143–144) ---
        dd sys_sigaction        ; 143 SYS_SIGACTION
        dd sys_sigreturn        ; 144 SYS_SIGRETURN
        ; --- v12.0 POSIX compliance (145–180) ---
        ; File descriptor operations
        dd sys_fstat            ; 145 SYS_FSTAT
        dd sys_ftruncate        ; 146 SYS_FTRUNCATE
        dd sys_fchmod           ; 147 SYS_FCHMOD
        dd sys_fchown           ; 148 SYS_FCHOWN
        dd sys_fsync            ; 149 SYS_FSYNC
        dd sys_link             ; 150 SYS_LINK
        dd sys_isatty           ; 151 SYS_ISATTY
        ; Session/process
        dd sys_setsid           ; 152 SYS_SETSID
        dd sys_getsid           ; 153 SYS_GETSID
        dd sys_wait             ; 154 SYS_WAIT
        dd sys_pause            ; 155 SYS_PAUSE
        dd sys_umask            ; 156 SYS_UMASK
        ; Signal extensions
        dd sys_sigpending       ; 157 SYS_SIGPENDING
        dd sys_sigsuspend       ; 158 SYS_SIGSUSPEND
        dd sys_setitimer        ; 159 SYS_SETITIMER
        dd sys_getitimer        ; 160 SYS_GETITIMER
        ; Environment / system
        dd sys_setenv           ; 161 SYS_SETENV
        dd sys_unsetenv         ; 162 SYS_UNSETENV
        dd sys_uname            ; 163 SYS_UNAME
        dd sys_utime            ; 164 SYS_UTIME
        dd sys_sysconf          ; 165 SYS_SYSCONF
        ; Identity
        dd sys_seteuid          ; 166 SYS_SETEUID
        dd sys_setegid          ; 167 SYS_SETEGID
        dd sys_setreuid         ; 168 SYS_SETREUID
        dd sys_setregid         ; 169 SYS_SETREGID
        ; Networking
        dd sys_sendto           ; 170 SYS_SENDTO
        dd sys_recvfrom         ; 171 SYS_RECVFROM
        dd sys_setsockopt       ; 172 SYS_SETSOCKOPT
        dd sys_getsockopt       ; 173 SYS_GETSOCKOPT
        dd sys_getsockname      ; 174 SYS_GETSOCKNAME
        dd sys_getpeername      ; 175 SYS_GETPEERNAME
        dd sys_shutdown         ; 176 SYS_SHUTDOWN
        ; Terminal
        dd sys_tcgetattr        ; 177 SYS_TCGETATTR
        dd sys_tcsetattr        ; 178 SYS_TCSETATTR
        dd sys_tcdrain          ; 179 SYS_TCDRAIN
        dd sys_tcflush          ; 180 SYS_TCFLUSH
        ; v12.0: errno
        dd sys_geterrno         ; 181 SYS_GETERRNO
        ; v14.0: process model
        dd sys_execve           ; 182 SYS_EXECVE
        ; v14.0: job control
        dd sys_tcsetpgrp        ; 183 SYS_TCSETPGRP
        dd sys_tcgetpgrp        ; 184 SYS_TCGETPGRP
        ; Demand-zero file mapping
        dd sys_mmap_file        ; 185 SYS_MMAP_FILE
        ; Reliability testing
        dd sys_faultinject      ; 186 SYS_FAULTINJECT
        ; M1: the executive. Object create/open/close/dup/query, the three
        ; waits, the operations that signal a waitable object, and the two
        ; read-only views a test and a soak run need.
        dd sys_object_create    ; 187 SYS_OBJECT_CREATE
        dd sys_object_open      ; 188 SYS_OBJECT_OPEN
        dd sys_object_close     ; 189 SYS_OBJECT_CLOSE
        dd sys_object_dup       ; 190 SYS_OBJECT_DUP
        dd sys_object_query     ; 191 SYS_OBJECT_QUERY
        dd sys_wait_one         ; 192 SYS_WAIT_ONE
        dd sys_wait_any         ; 193 SYS_WAIT_ANY
        dd sys_wait_all         ; 194 SYS_WAIT_ALL
        dd sys_event_set        ; 195 SYS_EVENT_SET
        dd sys_event_reset      ; 196 SYS_EVENT_RESET
        dd sys_mutant_release   ; 197 SYS_MUTANT_RELEASE
        dd sys_semaphore_release; 198 SYS_SEMAPHORE_RELEASE
        dd sys_object_stats     ; 199 SYS_OBJECT_STATS
        dd sys_token_query      ; 200 SYS_TOKEN_QUERY
        dd sys_svc_control      ; 201 SYS_SVC_CONTROL
        ; Interfaces over the Warren (202-203)
        dd sys_log_write        ; 202 SYS_LOG_WRITE
        dd sys_sett             ; 203 SYS_SETT
        ; Threads (204-205)
        dd sys_clone            ; 204 SYS_CLONE
        dd sys_thread_exit      ; 205 SYS_THREAD_EXIT
        dd sys_thread_detach    ; 206 SYS_THREAD_DETACH
        dd sys_thread_setprio   ; 207 SYS_THREAD_SETPRIO
        dd sys_thread_cancel    ; 208 SYS_THREAD_CANCEL
        dd sys_thread_testcancel ; 209 SYS_TESTCANCEL
        ; Reserved / unimplemented (206..511)
        times (SYSCALL_MAX - 210) dd syscall_handler.syscall_bad

;=======================================================================
; v10.0 POSIX compatibility syscall implementations (116–140)
;=======================================================================


;-----------------------------------------------------------------------
; sys_svc_control (201) - talk to the service manager about this task
;   In : EBX = operation
;          0  what was I asked?  -> EAX = 0 run, 1 stop requested, 2 stopped
;          1  I have stopped     -> EAX = 0 (the SCM notices on its next tick)
;          2  I refuse to stop   -> EAX = 0 (TOLD, not obeyed: the SCM still
;                                 kills a service that overruns its timeout)
;   Out: EAX = -1 when the caller is not a service task
;
; The answer lives in the service's own record, as the `Control` value, so what
; the SCM asked and what the service answered can both be read back with
; `sett get` - the stop protocol is state in the store, not a private channel.
; A service task is one whose TCB_SVC names a record; anything else is refused
; rather than given a default, because "not a service" must not look like "no
; stop requested".
;-----------------------------------------------------------------------
%include "kernel/syscall_services_signals.inc"
%include "kernel/syscall_posix.inc"
%include "kernel/syscall_network.inc"
%include "kernel/syscall_terminal_fd.inc"
%include "kernel/syscall_clock_identity.inc"
%include "kernel/syscall_process_console.inc"
%include "kernel/syscall_memory_disk.inc"
%include "kernel/syscall_admin.inc"

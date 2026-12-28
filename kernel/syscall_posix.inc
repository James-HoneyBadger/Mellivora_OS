sys_fstat:
        pushad
        cmp ebx, VFS_MAX_FDS
        jae .fstat_fail
        call vfs_fd_ptr
        cmp dword [edi + VFD_STATE], VFD_OPEN
        jne .fstat_fail
        cmp dword [edi + VFD_FS_TYPE], VFS_FS_HBFS
        jne .fstat_fail
        mov ebx, [edi + VFD_REAL_FD]
        cmp ebx, FD_MAX
        jae .fstat_fail
        mov esi, fd_table
        mov eax, ebx
        imul eax, FD_ENTRY_SIZE
        add esi, eax
        cmp dword [esi], FD_FLAG_CLOSED
        je  .fstat_fail
        ; validate stat_buf ptr
        mov eax, ecx
        push ecx
        mov ecx, 12
        call user_range_ok
        pop ecx
        jc  .fstat_fail
        ; Fill stat_buf
        mov eax, [esi + 4]              ; file size
        mov [ecx + 0], eax
        mov dword [ecx + 4], 1          ; type = regular file
        mov dword [ecx + 8], 0          ; mtime unknown (no filename stored in fd)
        mov dword [esp + 28], 0
        popad
        iretd
.fstat_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_ftruncate (146) — truncate a file by fd
;   In : EBX = fd, ECX = new size
;   Out: EAX = 0 / -1
;-----------------------------------------------------------------------
sys_ftruncate:
        pushad
        cmp ebx, FD_MAX
        jge .ftr_fail
        mov esi, fd_table
        mov eax, ebx
        imul eax, FD_ENTRY_SIZE
        add esi, eax
        cmp dword [esi], FD_FLAG_CLOSED
        je  .ftr_fail

        ; Calculate new block count (round new_size up to HBFS_BLOCK_SIZE)
        mov eax, ecx                    ; new size (bytes)
        add eax, HBFS_BLOCK_SIZE - 1
        xor edx, edx
        mov edi, HBFS_BLOCK_SIZE
        div edi                         ; EAX = new block count

        ; Compare with old block count
        mov edi, [esi + 16]             ; old block count
        cmp edi, eax
        jle .ftr_update_size            ; old <= new: no blocks to free

        ; Free excess blocks: start = start_block + new_count, count = old - new
        push eax                        ; save new block count
        push ecx                        ; save new size
        mov ebx, [esi + 8]             ; start_block
        add ebx, eax                    ; first excess block
        mov ecx, edi
        sub ecx, eax                    ; count to free
        mov eax, ebx
        call hbfs_free_blocks           ; hbfs_free_blocks(EAX=first, ECX=count)
        pop ecx                         ; restore new size
        pop eax                         ; restore new block count

        ; Update block count in fd entry
        mov [esi + 16], eax

.ftr_update_size:
        ; Update size in fd entry, and mark the handle as the one that set it:
        ; fd_close only writes a descriptor's size back to the directory for a
        ; handle that changed it, so without this a truncate is a change the
        ; close cannot see and the old length returns at the next open.
        mov [esi + 4], ecx
        or  dword [esi], FD_FLAG_DIRTY
        mov dword [esp + 28], 0
        popad
        iretd
.ftr_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_fchmod (147) — change mode by fd (stub: accepts call, returns 0)
; sys_fchown (148) — change owner by fd (stub: accepts call, returns 0)
; sys_fsync  (149) — flush fd to storage (write-through: no-op)
;-----------------------------------------------------------------------
sys_fchmod:
sys_fchown:
sys_fsync:
        pushad
        cmp ebx, FD_MAX
        jge .fchmod_fail
        mov esi, fd_table
        mov eax, ebx
        imul eax, FD_ENTRY_SIZE
        add esi, eax
        cmp dword [esi], FD_FLAG_CLOSED
        je  .fchmod_fail
        mov dword [esp + 28], 0
        popad
        iretd
.fchmod_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_link (150) — create a hard link
;   In : EBX = existing path, ECX = new path
;   Out: EAX = 0 / -1
;
; HBFS v3 has no link-count field. The previous implementation copied a
; directory entry without one, so deleting either name freed blocks still used
; by the other. Refuse the call until HBFS v4 adds link counts (Phase 3).
;-----------------------------------------------------------------------
sys_link:
        mov eax, -1
        iretd

;-----------------------------------------------------------------------
; sys_isatty (151) — test if fd refers to a terminal
;   In : EBX = fd
;   Out: EAX = 1 if TTY, 0 if not
; Conventionally fds 0-2 are stdin/stdout/stderr (console / TTY).
;-----------------------------------------------------------------------
sys_isatty:
        pushad
        cmp ebx, 3
        jl  .isatty_yes
        mov dword [esp + 28], 0
        popad
        iretd
.isatty_yes:
        mov dword [esp + 28], 1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_setsid (152) — create a new session
;   Out: EAX = new SID (= PID) or -1 if already process group leader
;-----------------------------------------------------------------------
sys_setsid:
        pushad
        call sched_get_current_task
        test eax, eax
        jz  .setsid_fail
        mov edi, eax
        ; POSIX: fail if already a process group leader (PID == PGID)
        mov eax, [edi + TCB_PID]
        cmp eax, [edi + TCB_PGID]
        je  .setsid_fail
        ; Create new session: SID = PGID = PID
        mov [edi + TCB_SID],  eax
        mov [edi + TCB_PGID], eax
        mov [esp + 28], eax
        popad
        iretd
.setsid_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_getsid (153) — get session ID
;   In : EBX = pid (0 = self)
;   Out: EAX = SID or -1
;-----------------------------------------------------------------------
sys_getsid:
        pushad
        test ebx, ebx
        jnz .getsid_bypid
        ; Self
        call sched_get_current_task
        test eax, eax
        jz  .getsid_fail
        mov eax, [eax + TCB_SID]
        mov [esp + 28], eax
        popad
        iretd
.getsid_bypid:
        ; Find by PID
        mov edi, task_table
        xor ecx, ecx
.getsid_scan:
        cmp ecx, MAX_TASKS
        jge .getsid_fail
        cmp dword [edi + TCB_STATE], TASK_FREE
        je  .getsid_next
        cmp [edi + TCB_PID], ebx
        je  .getsid_found
.getsid_next:
        add edi, TCB_SIZE
        inc ecx
        jmp .getsid_scan
.getsid_found:
        mov eax, [edi + TCB_SID]
        mov [esp + 28], eax
        popad
        iretd
.getsid_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_wait (154) — wait for any child to exit
;   In : EBX = pointer to int status (may be 0)
;   Out: EAX = child PID or -1 (no children or none zombie yet)
; Equivalent to waitpid(-1, status, WNOHANG).
;-----------------------------------------------------------------------
sys_wait:
        pushad
        call sched_get_current_task
        test eax, eax
        jz  .wait_fail
        mov esi, eax            ; parent TCB
        mov eax, [esi + TCB_PID]
        ; Scan for any ZOMBIE child (PPID == our PID)
        mov edi, task_table
        xor ecx, ecx
.wait_scan:
        cmp ecx, MAX_TASKS
        jge .wait_fail
        cmp dword [edi + TCB_STATE], TASK_ZOMBIE
        jne .wait_next
        cmp [edi + TCB_PPID], eax
        je  .wait_found
.wait_next:
        add edi, TCB_SIZE
        inc ecx
        jmp .wait_scan
.wait_found:
        ; Optionally write exit code
        test ebx, ebx
        jz  .wait_no_store
        mov eax, ebx
        call validate_user_ptr
        jc  .wait_no_store
        mov eax, [edi + TCB_EXIT_CODE]
        mov [ebx], eax
.wait_no_store:
        ; Reap the zombie. task_count was already decremented when the task
        ; became a zombie (sched_exit_task); decrementing again here would make
        ; the count drift below the number of live tasks and stall preemption.
        mov eax, [edi + TCB_PID]
        mov dword [edi + TCB_STATE], TASK_FREE
        mov [esp + 28], eax
        popad
        iretd
.wait_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_pause (155) — suspend until a signal is received
;   Out: EAX = -1 (always interrupted by a signal / EINTR)
; Uses sys_sleep mechanism with TCB_WAKEUP=0 (indefinite block).
;-----------------------------------------------------------------------
sys_pause:
        cmp dword [task_count], 0
        je  .pause_notask

        pushad
        ; Find RUNNING task
        mov edi, task_table
        xor edx, edx
.pause_find:
        cmp edx, MAX_TASKS
        jge .pause_pop_fail
        cmp dword [edi + TCB_STATE], TASK_RUNNING
        je  .pause_block
        add edi, TCB_SIZE
        inc edx
        jmp .pause_find
.pause_block:
        ; Return value = -1 (EINTR) stored in EAX slot of pushad frame
        mov dword [esp + 28], -1
        ; Block indefinitely (WAKEUP=0 skipped by sched_wake_sleepers)
        mov dword [edi + TCB_WAKEUP], 0
        mov dword [edi + TCB_STATE], TASK_BLOCKED
        mov [edi + TCB_ESP], esp
        ; Try to switch to another task
        mov ecx, MAX_TASKS
        mov esi, edx
.pause_scan:
        inc esi
        cmp esi, MAX_TASKS
        jb  .pause_check_state
        xor esi, esi
.pause_check_state:
        mov eax, esi
        imul eax, TCB_SIZE
        lea ebx, [task_table + eax]
        cmp dword [ebx + TCB_STATE], TASK_READY
        je  .pause_switch
        dec ecx
        jnz .pause_scan
        ; No other task — unblock self immediately
        mov dword [edi + TCB_STATE], TASK_RUNNING
.pause_pop_fail:
        popad
        iretd
.pause_switch:
        ; EDI = outgoing task TCB, EBX = incoming task TCB
        call sched_swap_fd_tables
        call sched_swap_fpu
        mov dword [ebx + TCB_STATE], TASK_RUNNING
        mov [task_current], esi
        mov eax, ebx
        call sched_apply_cr3
        mov eax, [ebx + TCB_KSTACK]
        mov [tss_struct + 4], eax
        mov esp, [ebx + TCB_ESP]
        popad
        iretd
.pause_notask:
        mov eax, -1
        iretd

;-----------------------------------------------------------------------
; sys_umask (156) — get/set file creation mask
;   In : EBX = new mask (0777 range) or 0xFFFFFFFF to just query
;   Out: EAX = old mask
;-----------------------------------------------------------------------
sys_umask:
        pushad
        call sched_get_current_task
        test eax, eax
        jz  .umask_default
        mov edi, eax
        mov eax, [edi + TCB_UMASK]     ; old mask
        mov [esp + 28], eax
        cmp ebx, 0FFFFFFFFh
        je  .umask_done
        and ebx, 0777o                 ; keep 9 permission bits only
        mov [edi + TCB_UMASK], ebx
.umask_done:
        popad
        iretd
.umask_default:
        mov dword [esp + 28], 022h
        popad
        iretd

;-----------------------------------------------------------------------
; sys_sigpending (157) — get pending signal bitmask
;   In : EBX = pointer to 32-bit sigset to fill
;   Out: EAX = 0 / -1
;-----------------------------------------------------------------------
sys_sigpending:
        pushad
        mov eax, ebx
        call validate_user_ptr
        jc  .sigpend_fail
        call sched_get_current_task
        test eax, eax
        jz  .sigpend_zero
        mov ecx, [eax + TCB_SIG_PEND]
        and ecx, [eax + TCB_SIG_MASK]  ; POSIX: return signals that are both pending and blocked
        jmp .sigpend_store
.sigpend_zero:
        xor ecx, ecx
.sigpend_store:
        mov [ebx], ecx
        mov dword [esp + 28], 0
        popad
        iretd
.sigpend_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_sigsuspend (158) — atomically set signal mask and suspend
;   In : EBX = pointer to new signal mask (sigset_t = 32-bit)
;   Out: EAX = -1 (always EINTR)
; Saves current mask in TCB_SAVED_MASK, installs new mask, then blocks.
; The signal delivery path in sched_deliver_signals restores the old mask.
;-----------------------------------------------------------------------
sys_sigsuspend:
        cmp dword [task_count], 0
        je  .ssusp_notask
        pushad
        mov eax, ebx
        call validate_user_ptr
        jc  .ssusp_fail_pop
        ; Find RUNNING task
        mov edi, task_table
        xor edx, edx
.ssusp_find:
        cmp edx, MAX_TASKS
        jge .ssusp_fail_pop
        cmp dword [edi + TCB_STATE], TASK_RUNNING
        je  .ssusp_block
        add edi, TCB_SIZE
        inc edx
        jmp .ssusp_find
.ssusp_block:
        ; Save current mask, apply new mask
        mov eax, [edi + TCB_SIG_MASK]
        mov [edi + TCB_SAVED_MASK], eax
        mov eax, [ebx]
        and eax, ~(1 << SIGKILL)        ; SIGKILL always deliverable
        mov [edi + TCB_SIG_MASK], eax
        ; Return -1 (EINTR)
        mov dword [esp + 28], -1
        ; Block indefinitely
        mov dword [edi + TCB_WAKEUP], 0
        mov dword [edi + TCB_STATE], TASK_BLOCKED
        mov [edi + TCB_ESP], esp
        ; Switch to another task
        mov ecx, MAX_TASKS
        mov esi, edx
.ssusp_scan:
        inc esi
        cmp esi, MAX_TASKS
        jb  .ssusp_check_state
        xor esi, esi
.ssusp_check_state:
        mov eax, esi
        imul eax, TCB_SIZE
        lea ebx, [task_table + eax]
        cmp dword [ebx + TCB_STATE], TASK_READY
        je  .ssusp_switch
        dec ecx
        jnz .ssusp_scan
        ; No other task — restore mask and unblock self
        mov edi, task_table
        xor edx, edx
.ssusp_find_self:
        cmp dword [edi + TCB_STATE], TASK_BLOCKED
        je  .ssusp_restore_self
        add edi, TCB_SIZE
        inc edx
        jmp .ssusp_find_self
.ssusp_restore_self:
        mov eax, [edi + TCB_SAVED_MASK]
        mov [edi + TCB_SIG_MASK], eax
        mov dword [edi + TCB_STATE], TASK_RUNNING
.ssusp_fail_pop:
        mov dword [esp + 28], -1
        popad
        iretd
.ssusp_switch:
        ; EDI = outgoing task TCB, EBX = incoming task TCB
        call sched_swap_fd_tables
        call sched_swap_fpu
        mov dword [ebx + TCB_STATE], TASK_RUNNING
        mov [task_current], esi
        mov eax, ebx
        call sched_apply_cr3
        mov eax, [ebx + TCB_KSTACK]
        mov [tss_struct + 4], eax
        mov esp, [ebx + TCB_ESP]
        popad
        iretd
.ssusp_notask:
        mov eax, -1
        iretd

;-----------------------------------------------------------------------
; sys_setitimer (159) — set/query an interval timer
;   In : EBX = which (0=ITIMER_REAL only supported)
;        ECX = ptr to new itimerval { it_interval: {sec,usec}, it_value: {sec,usec} }
;             (16 bytes; pass 0 to query only)
;        EDX = ptr to old itimerval to fill (may be 0)
;   Out: EAX = 0 / -1
; itimerval layout: [0]=intv_sec [4]=intv_usec [8]=val_sec [12]=val_usec
;-----------------------------------------------------------------------
ITIMER_REAL     equ 0
USEC_PER_TICK   equ 10000       ; 100 Hz → 10,000 µs per tick

sys_setitimer:
        pushad
        cmp ebx, ITIMER_REAL    ; only ITIMER_REAL supported
        jne .sitimer_fail
        call sched_get_current_task
        test eax, eax
        jz  .sitimer_fail
        mov edi, eax            ; EDI = TCB
        ; Optionally fill old itimerval (EDX = old ptr, ECX = new ptr)
        test edx, edx
        jz  .sitimer_no_old
        push edx                ; save old ptr on stack
        mov eax, edx
        call validate_user_ptr
        jc  .sitimer_fail_pop
        ; it_interval: ticks → sec + usec
        mov ebx, [edi + TCB_ITIMER_INT]
        xor edx, edx
        mov eax, ebx
        mov ebx, 100
        div ebx                 ; eax = sec, edx = leftover ticks
        pop ebx                 ; ebx = old ptr
        mov [ebx + 0], eax      ; it_interval.tv_sec
        imul edx, edx, USEC_PER_TICK
        mov [ebx + 4], edx      ; it_interval.tv_usec
        ; it_value
        mov eax, [edi + TCB_ITIMER_VAL]
        xor edx, edx
        mov esi, 100
        div esi
        mov [ebx + 8],  eax
        imul edx, edx, USEC_PER_TICK
        mov [ebx + 12], edx
.sitimer_no_old:
        ; Apply new itimerval if provided (ECX = new ptr)
        test ecx, ecx
        jz  .sitimer_ok
        mov eax, ecx
        call validate_user_ptr
        jc  .sitimer_fail
        ; Convert it_value to ticks
        mov eax, [ecx + 8]      ; it_value.tv_sec
        mov ebx, 100
        imul eax, ebx
        push eax
        mov eax, [ecx + 12]     ; it_value.tv_usec
        xor edx, edx
        mov ebx, USEC_PER_TICK
        div ebx
        pop ebx
        add eax, ebx
        mov [edi + TCB_ITIMER_VAL], eax
        ; Convert it_interval to ticks
        mov eax, [ecx + 0]      ; it_interval.tv_sec
        mov ebx, 100
        imul eax, ebx
        push eax
        mov eax, [ecx + 4]      ; it_interval.tv_usec
        xor edx, edx
        mov ebx, USEC_PER_TICK
        div ebx
        pop ebx
        add eax, ebx
        mov [edi + TCB_ITIMER_INT], eax
.sitimer_ok:
        mov dword [esp + 28], 0
        popad
        iretd
.sitimer_fail_pop:
        add esp, 4              ; discard saved old ptr
.sitimer_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_getitimer (160) — query interval timer
;   In : EBX = which (0=ITIMER_REAL)
;        ECX = ptr to itimerval to fill
;   Out: EAX = 0 / -1
;-----------------------------------------------------------------------
sys_getitimer:
        pushad
        cmp ebx, ITIMER_REAL
        jne .gitimer_fail
        mov eax, ecx
        call validate_user_ptr
        jc  .gitimer_fail
        call sched_get_current_task
        test eax, eax
        jz  .gitimer_fail
        mov edi, eax
        ; it_interval
        mov eax, [edi + TCB_ITIMER_INT]
        xor edx, edx
        mov ebx, 100
        div ebx
        mov [ecx + 0], eax      ; it_interval.tv_sec
        imul edx, edx, USEC_PER_TICK
        mov [ecx + 4], edx      ; it_interval.tv_usec
        ; it_value
        mov eax, [edi + TCB_ITIMER_VAL]
        xor edx, edx
        div ebx
        mov [ecx + 8],  eax     ; it_value.tv_sec
        imul edx, edx, USEC_PER_TICK
        mov [ecx + 12], edx     ; it_value.tv_usec
        mov dword [esp + 28], 0
        popad
        iretd
.gitimer_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_setenv (161) — set environment variable
;   In : EBX = name ptr, ECX = value ptr, EDX = overwrite flag
;   Out: EAX = 0 / -1
;-----------------------------------------------------------------------
sys_setenv:
        pushad
        mov eax, ebx
        call validate_user_ptr
        jc  .setenv_fail
        ; Validate the value string too: it is copied from ring 3 below. Scan
        ; its length (capped at the entry size) and check the whole range.
        mov ebp, ecx
        xor edi, edi
.setenv_vscan:
        cmp byte [ebp + edi], 0
        je  .setenv_vscanned
        inc edi
        cmp edi, ENV_ENTRY_SIZE - 1
        jb  .setenv_vscan
.setenv_vscanned:
        inc edi
        mov eax, ebp
        mov ecx, edi
        call user_range_ok
        jc  .setenv_fail
        mov ecx, ebp
        ; Scan env_table for existing NAME= match
        xor ecx, ecx
        mov edi, env_table
.setenv_scan:
        cmp ecx, ENV_MAX
        jge .setenv_notfound
        cmp byte [edi], 0       ; empty slot
        je  .setenv_use_slot
        ; Compare name against slot
        push esi
        push edi
        push ecx
        mov esi, ebx            ; name to set
        ; find '=' in slot
.setenv_cmp:
        mov al, [esi]
        mov ah, [edi]
        cmp ah, '='
        je  .setenv_cmp_end
        cmp al, ah
        jne .setenv_cmp_no
        test al, al
        jz  .setenv_cmp_end     ; both ended without '='
        inc esi
        inc edi
        jmp .setenv_cmp
.setenv_cmp_end:
        ; Name matches if we stopped at '=' in slot and null in name
        cmp byte [edi], '='
        jne .setenv_cmp_no
        cmp byte [esi], 0
        jne .setenv_cmp_no
        ; Match!
        pop ecx
        pop edi
        pop esi
        ; If overwrite=0, do nothing
        test edx, edx
        jz  .setenv_done_ok
        jmp .setenv_write
.setenv_cmp_no:
        pop ecx
        pop edi
        pop esi
        add edi, ENV_ENTRY_SIZE
        inc ecx
        jmp .setenv_scan
.setenv_notfound:
        ; Find an empty slot
        xor ecx, ecx
        mov edi, env_table
.setenv_find_empty:
        cmp ecx, ENV_MAX
        jge .setenv_fail
        cmp byte [edi], 0
        je  .setenv_use_slot
        add edi, ENV_ENTRY_SIZE
        inc ecx
        jmp .setenv_find_empty
.setenv_use_slot:
.setenv_write:
        ; Write "NAME=VALUE\0" into edi
        ; ECX = value ptr (pushed as part of pushad), EDX = overwrite flag
        ; Retrieve value ptr from pushad frame: ECX slot = [esp+24]
        ; (8 regs pushed: EDI,ESI,EBP,origESP,EBX,EDX,ECX,EAX → ECX at offset 24)
        mov esi, [esp + 24]     ; ECX from pushad = value ptr
        push esi                ; save value ptr
        mov esi, ebx            ; name
        mov ecx, ENV_ENTRY_SIZE - 2
.se_copy_name:
        mov al, [esi]
        test al, al
        jz  .se_name_done
        mov [edi], al
        inc esi
        inc edi
        dec ecx
        jz  .se_trunc
        jmp .se_copy_name
.se_name_done:
        mov byte [edi], '='
        inc edi
        dec ecx
        pop esi                 ; restore value ptr
        push esi
.se_copy_val:
        mov al, [esi]
        mov [edi], al
        inc esi
        inc edi
        dec ecx
        test al, al
        jz  .se_val_done
        jnz .se_copy_val
.se_trunc:
        mov byte [edi], 0
.se_val_done:
        pop esi                 ; balance stack
.setenv_done_ok:
        mov dword [esp + 28], 0
        popad
        iretd
.setenv_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_unsetenv (162) — remove environment variable
;   In : EBX = name ptr
;   Out: EAX = 0 / -1
;-----------------------------------------------------------------------
sys_unsetenv:
        pushad
        mov eax, ebx
        call validate_user_ptr
        jc  .unsetenv_fail
        xor ecx, ecx
        mov edi, env_table
.unsetenv_scan:
        cmp ecx, ENV_MAX
        jge .unsetenv_fail
        cmp byte [edi], 0
        je  .unsetenv_next
        ; Compare name
        push esi
        push edi
        mov esi, ebx
.unset_cmp:
        mov al, [esi]
        mov ah, [edi]
        cmp ah, '='
        je  .unset_cmp_end
        cmp al, ah
        jne .unset_cmp_no
        test al, al
        jz  .unset_cmp_end
        inc esi
        inc edi
        jmp .unset_cmp
.unset_cmp_end:
        cmp byte [edi], '='
        jne .unset_cmp_no
        cmp byte [esi], 0
        jne .unset_cmp_no
        ; Match — zero this slot
        pop edi
        pop esi
        push ecx
        xor eax, eax
        mov ecx, ENV_ENTRY_SIZE / 4
        rep stosd
        pop ecx
        mov dword [esp + 28], 0
        popad
        iretd
.unset_cmp_no:
        pop edi
        pop esi
.unsetenv_next:
        add edi, ENV_ENTRY_SIZE
        inc ecx
        jmp .unsetenv_scan
.unsetenv_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_uname (163) — get OS identification
;   In : EBX = ptr to utsname { sysname[65] nodename[65] release[65]
;                                version[65] machine[65] } = 325 bytes
;   Out: EAX = 0 / -1
;-----------------------------------------------------------------------
sys_uname:
        pushad
        mov eax, ebx
        call validate_user_ptr
        jc  .uname_fail
        ; sysname
        push edi
        mov edi, ebx
        mov esi, .uname_sysname
        call .uname_copyfield
        add edi, 65
        mov esi, .uname_nodename
        call .uname_copyfield
        add edi, 65
        mov esi, .uname_release
        call .uname_copyfield
        add edi, 65
        mov esi, .uname_version
        call .uname_copyfield
        add edi, 65
        mov esi, .uname_machine
        call .uname_copyfield
        pop edi
        mov dword [esp + 28], 0
        popad
        iretd
.uname_copyfield:
        ; Copy null-terminated string from ESI to EDI (max 64 chars + null)
        push ecx
        mov ecx, 64
.ucf_loop:
        lodsb
        stosb
        test al, al
        jz  .ucf_done
        dec ecx
        jnz .ucf_loop
        mov byte [edi], 0
.ucf_done:
        pop ecx
        ret
.uname_fail:
        mov dword [esp + 28], -1
        popad
        iretd
.uname_sysname:  db 'Mellivora', 0
.uname_nodename: db 'mellivora', 0
.uname_release:  db '15.1.1', 0
.uname_version:  db 'Mellivora OS v15.1.1 (POSIX)', 0
.uname_machine:  db 'i686', 0

;-----------------------------------------------------------------------
; sys_utime (164) — set file access/modification times
;   In : EBX = path ptr
;        ECX = ptr to utimbuf { actime, modtime } (8 bytes), or 0 = now
;   Out: EAX = 0 / -1
;-----------------------------------------------------------------------
sys_utime:
        pushad
        mov eax, ebx
        call validate_user_ptr
        jc  .utime_fail
        ; Find the file
        mov esi, ebx
        call hbfs_find_file_global
        jc  .utime_fail
        ; Get new mtime
        test ecx, ecx
        jz  .utime_use_now
        mov eax, ecx
        call validate_user_ptr
        jc  .utime_fail
        mov eax, [ecx + 4]      ; utimbuf.modtime
        jmp .utime_apply
.utime_use_now:
        call rtc_get_timestamp  ; get current Unix-like timestamp into EAX
.utime_apply:
        mov [edi + HBFS_DE_MTIME], eax
        ; Flush the directory entry (compute entry index from ptr)
        push edi
        mov eax, edi
        sub eax, hbfs_dir_buf
        mov ecx, HBFS_DIR_ENTRY_SIZE
        xor edx, edx
        div ecx
        pop edi
        call hbfs_flush_dir_entry
        cmp dword [hbfs_find_file_global.gff_moved], 1
        jne .utime_no_restore
        call gff_restore_cwd
.utime_no_restore:
        mov dword [esp + 28], 0
        popad
        iretd
.utime_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_sysconf (165) — query system configuration limits
;   In : EBX = name (_SC_* constant)
;   Out: EAX = value or -1 if unknown
;-----------------------------------------------------------------------
_SC_ARG_MAX     equ 0
_SC_CHILD_MAX   equ 1
_SC_CLK_TCK     equ 2
_SC_NGROUPS_MAX equ 3
_SC_OPEN_MAX    equ 4
_SC_PAGESIZE    equ 28
_SC_PAGE_SIZE   equ 28

sys_sysconf:
        pushad
        cmp ebx, _SC_ARG_MAX
        je  .sc_arg_max
        cmp ebx, _SC_CHILD_MAX
        je  .sc_child_max
        cmp ebx, _SC_CLK_TCK
        je  .sc_clk_tck
        cmp ebx, _SC_NGROUPS_MAX
        je  .sc_ngroups_max
        cmp ebx, _SC_OPEN_MAX
        je  .sc_open_max
        cmp ebx, _SC_PAGESIZE
        je  .sc_pagesize
        mov dword [esp + 28], -1
        popad
        iretd
.sc_arg_max:
        mov dword [esp + 28], 256
        jmp .sc_done
.sc_child_max:
        mov dword [esp + 28], MAX_TASKS
        jmp .sc_done
.sc_clk_tck:
        mov dword [esp + 28], 100       ; 100 Hz
        jmp .sc_done
.sc_ngroups_max:
        mov dword [esp + 28], 0
        jmp .sc_done
.sc_open_max:
        mov dword [esp + 28], FD_MAX
        jmp .sc_done
.sc_pagesize:
        mov dword [esp + 28], 4096
.sc_done:
        popad
        iretd

;-----------------------------------------------------------------------
; sys_seteuid (166) / sys_setegid (167) — set effective UID/GID
;   In : EBX = new euid / new egid
;   Out: EAX = 0 / -1 (EPERM)
;-----------------------------------------------------------------------
sys_seteuid:
        pushad
        call sched_get_current_task
        test eax, eax
        jz  .seteuid_ok         ; shell = root
        mov edi, eax
        cmp dword [edi + TCB_UID], 0    ; root?
        je  .seteuid_apply
        cmp ebx, [edi + TCB_UID]        ; setting to real UID?
        je  .seteuid_apply
        cmp ebx, [edi + TCB_EUID]       ; already set to euid?
        je  .seteuid_apply
        jmp .seteuid_fail
.seteuid_apply:
        mov [edi + TCB_EUID], ebx
.seteuid_ok:
        mov dword [esp + 28], 0
        popad
        iretd
.seteuid_fail:
        mov dword [esp + 28], -1
        popad
        iretd

sys_setegid:
        pushad
        call sched_get_current_task
        test eax, eax
        jz  .setegid_ok
        mov edi, eax
        cmp dword [edi + TCB_UID], 0
        je  .setegid_apply
        cmp ebx, [edi + TCB_GID]
        je  .setegid_apply
        cmp ebx, [edi + TCB_EGID]
        je  .setegid_apply
        jmp .setegid_fail
.setegid_apply:
        mov [edi + TCB_EGID], ebx
.setegid_ok:
        mov dword [esp + 28], 0
        popad
        iretd
.setegid_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_setreuid (168) — set real and effective UID
;   In : EBX = ruid (-1 = keep current), ECX = euid (-1 = keep current)
;   Out: EAX = 0 / -1 (EPERM)
;-----------------------------------------------------------------------
sys_setreuid:
        pushad
        call sched_get_current_task
        test eax, eax
        jz  .setreuid_ok
        mov edi, eax
        mov eax, [edi + TCB_UID]
        ; Root can set anything; non-root restricted
        cmp eax, 0
        je  .setreuid_apply
        ; Non-root: new ruid must be current ruid OR euid (POSIX)
        cmp ebx, -1
        je  .setreuid_chk_euid
        cmp ebx, eax                    ; == current ruid?
        je  .setreuid_chk_euid          ; yes, allowed
        cmp ebx, [edi + TCB_EUID]       ; == current euid?
        jne .setreuid_fail              ; neither → EPERM
.setreuid_chk_euid:
        cmp ecx, -1
        je  .setreuid_apply
        cmp ecx, eax
        jne .setreuid_fail
.setreuid_apply:
        cmp ebx, -1
        je  .setreuid_skip_r
        mov [edi + TCB_UID], ebx
.setreuid_skip_r:
        cmp ecx, -1
        je  .setreuid_ok
        mov [edi + TCB_EUID], ecx
.setreuid_ok:
        mov dword [esp + 28], 0
        popad
        iretd
.setreuid_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_setregid (169) — set real and effective GID
;   In : EBX = rgid (-1 = keep), ECX = egid (-1 = keep)
;   Out: EAX = 0 / -1
;-----------------------------------------------------------------------
sys_setregid:
        pushad
        call sched_get_current_task
        test eax, eax
        jz  .setregid_ok
        mov edi, eax
        cmp dword [edi + TCB_UID], 0
        je  .setregid_apply
        cmp ebx, -1
        je  .setregid_chk_egid
        cmp ebx, [edi + TCB_GID]
        jne .setregid_fail
.setregid_chk_egid:
        cmp ecx, -1
        je  .setregid_apply
        cmp ecx, [edi + TCB_GID]
        jne .setregid_fail
.setregid_apply:
        cmp ebx, -1
        je  .setregid_skip_r
        mov [edi + TCB_GID], ebx
.setregid_skip_r:
        cmp ecx, -1
        je  .setregid_ok
        mov [edi + TCB_EGID], ecx
.setregid_ok:
        mov dword [esp + 28], 0
        popad
        iretd
.setregid_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; Networking POSIX extensions (170–176)
;-----------------------------------------------------------------------

;-----------------------------------------------------------------------
; sys_sendto (170) — send data, optionally to a specific address (UDP)
;   In : EBX=fd ECX=buf EDX=len ESI=flags EDI=sockaddr_in* (may be 0)
;   Out: EAX = bytes sent or -1
; For TCP, delegates to SYS_SEND. For UDP with addr, sets dest and sends.
;-----------------------------------------------------------------------

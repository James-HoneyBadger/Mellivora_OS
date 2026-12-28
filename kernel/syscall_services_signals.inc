sys_svc_control:
        push ebx
        push ecx
        push edx
        push esi
        push edi
        call sched_get_current_task
        test eax, eax
        jz .sscv_no
        mov edi, [eax + TCB_SVC]
        cmp edi, -1
        je .sscv_no
        cmp edi, [svc_count]
        jae .sscv_no
        mov eax, edi
        call svc_slot                    ; EDI = record
        lea esi, [edi + SVC_F_NAME]
        call svc_build_path              ; ESI = svc_path_buf
        cmp ebx, 0
        je .sscv_read
        cmp ebx, 1
        je .sscv_stopped
        cmp ebx, 2
        je .sscv_stopped                 ; a refusal is recorded as the answer
        jmp .sscv_no
.sscv_read:
        call svc_ctl_get
        jmp .sscv_out
.sscv_stopped:
        mov ebx, SVC_CTL_STOPPED
        call svc_ctl_set
        xor eax, eax
        jmp .sscv_out
.sscv_no:
        mov eax, -1
.sscv_out:
        pop edi
        pop esi
        pop edx
        pop ecx
        pop ebx
        ret

;-----------------------------------------------------------------------
; sys_alarm (140) — schedule SIGALRM delivery after N seconds
;   In : EBX = seconds (0 = cancel any pending alarm)
;   Out: EAX = seconds remaining before the previous alarm was due to
;              fire (0 if no previous alarm was set or it already fired)
;
; The PIT fires at 100 Hz; one second = 100 ticks.
; sched_check_alarms() is called every tick from irq_timer and sets
; TCB_SIG_PEND bit SIGALRM when the deadline is reached.
;-----------------------------------------------------------------------
sys_alarm:
        pushad
        call sched_get_current_task     ; EAX = TCB ptr or 0
        test eax, eax
        jz .sa_notask

        mov [.sa_tcb], eax              ; save TCB ptr

        ; --- Compute remaining from previous alarm (return value) ---
        xor ecx, ecx                    ; default previous = 0
        mov eax, [eax + TCB_ALARM]     ; current deadline tick (or 0)
        test eax, eax
        jz .sa_set                      ; no previous alarm
        mov edi, [tick_count]
        cmp eax, edi
        jbe .sa_set                     ; already fired or at this tick
        sub eax, edi                    ; ticks remaining
        add eax, 99                     ; ceiling
        xor edx, edx
        mov ecx, 100
        div ecx                         ; EAX = seconds remaining
        mov ecx, eax                    ; ECX = prev_secs

.sa_set:
        mov eax, [.sa_tcb]
        test ebx, ebx
        jz .sa_cancel
        ; deadline tick = tick_count + seconds * 100
        push ecx                        ; save prev_secs
        mov ecx, 100
        imul ecx, ebx                   ; ECX = ticks = 100 * seconds
        add ecx, [tick_count]
        mov [eax + TCB_ALARM], ecx
        pop ecx                         ; restore prev_secs
        jmp .sa_done

.sa_cancel:
        mov dword [eax + TCB_ALARM], 0
        jmp .sa_done

.sa_notask:
        xor ecx, ecx
.sa_done:
        mov [esp + 28], ecx
        popad
        iretd

.sa_tcb:        dd 0

;=======================================================================
; v10.0 HBFS v3 extended attribute syscalls (141–142)
;=======================================================================

;-----------------------------------------------------------------------
; sys_getxattr (141) — read a named extended attribute of a file
;   In : EBX = filename_ptr (null-terminated)
;        ECX = key_ptr (null-terminated, ≤ 63 chars)
;        EDX = value_buf (output buffer)
;        ESI = value_buf_max (max bytes to copy into EDX)
;   Out: EAX = value length (bytes written), or -1 on failure
;-----------------------------------------------------------------------
sys_getxattr:
        pushad
        mov [.sgxa_key],    ecx
        mov [.sgxa_valbuf], edx
        mov [.sgxa_valsz],  esi

        ; Validate user pointers
        mov eax, ebx
        call validate_user_ptr
        jc .sgxa_fail
        mov eax, [.sgxa_key]
        call validate_user_ptr
        jc .sgxa_fail
        mov eax, [.sgxa_valbuf]
        call validate_user_ptr
        jc .sgxa_fail
        ; Validate the whole output range too, not just its base.
        mov eax, [.sgxa_valbuf]
        mov ecx, [.sgxa_valsz]
        call user_range_ok
        jc .sgxa_fail

        ; Filesystem must expose the xattr feature
        test dword [hbfs_super_buf + HBFS_SB_FEATURES], HBFS_FEAT_XATTR
        jz .sgxa_fail

        ; Locate the directory entry
        call hbfs_load_root_dir
        call hbfs_find_entry        ; EBX=filename → EAX=index or -1, EDI=entry ptr
        test eax, eax
        js .sgxa_fail

        ; Call kernel helper: EBX=entry_ptr ECX=key_ptr EDX=val_buf ESI=max
        mov ebx, edi
        mov ecx, [.sgxa_key]
        mov edx, [.sgxa_valbuf]
        mov esi, [.sgxa_valsz]
        call hbfs_xattr_get         ; → EAX = length or -1
        mov [esp + 28], eax
        popad
        iretd

.sgxa_fail:
        mov dword [esp + 28], -1
        popad
        iretd

.sgxa_key:    dd 0
.sgxa_valbuf: dd 0
.sgxa_valsz:  dd 0

;-----------------------------------------------------------------------
; sys_setxattr (142) — create or update a named extended attribute
;   In : EBX = filename_ptr (null-terminated)
;        ECX = key_ptr   (null-terminated, ≤ 63 chars)
;        EDX = value_ptr (null-terminated, ≤ 63 chars)
;   Out: EAX = 0 on success, -1 on failure
;
; Upgrades formats older than HBFS v3 and enables their xattr flag.
; Current v3/v4 volumes retain their version. Flushes the directory entry.
;-----------------------------------------------------------------------
sys_setxattr:
        pushad
        mov [.ssxa_key],    ecx
        mov [.ssxa_valptr], edx

        ; Validate user pointers
        mov eax, ebx
        call validate_user_ptr
        jc .ssxa_fail
        mov eax, [.ssxa_key]
        call validate_user_ptr
        jc .ssxa_fail
        mov eax, [.ssxa_valptr]
        call validate_user_ptr
        jc .ssxa_fail

        ; Locate the directory entry
        call hbfs_load_root_dir
        call hbfs_find_entry        ; EBX=filename → EAX=index or -1, EDI=entry ptr
        test eax, eax
        js .ssxa_fail
        mov [.ssxa_entry_idx], eax  ; save for flush

        ; Upgrade older formats only; v4 already supports xattrs.
        cmp  dword [hbfs_super_buf + 4], HBFS_VERSION_V3
        jae  .ssxa_call
        mov  dword [hbfs_super_buf + 4], HBFS_VERSION_V3
        or   dword [hbfs_super_buf + HBFS_SB_FEATURES], HBFS_FEAT_XATTR
        push eax
        mov  eax, HBFS_SUPERBLOCK_LBA
        mov  ecx, 1
        mov  esi, hbfs_super_buf
        call ata_write_sectors
        pop  eax

.ssxa_call:
        ; Call kernel helper: EBX=entry_ptr ECX=key_ptr EDX=val_ptr
        mov ebx, edi
        mov ecx, [.ssxa_key]
        mov edx, [.ssxa_valptr]
        call hbfs_xattr_set         ; → EAX = 0 or -1
        test eax, eax
        js .ssxa_fail

        ; Persist updated XATTR_LBA / XATTR_COUNT fields in directory sector
        call hbfs_save_root_dir
        jc   .ssxa_fail

        mov dword [esp + 28], 0
        popad
        iretd

.ssxa_fail:
        mov dword [esp + 28], -1
        popad
        iretd

.ssxa_key:       dd 0
.ssxa_valptr:    dd 0
.ssxa_entry_idx: dd 0

;=======================================================================
; v11.0 syscalls — user-space signal delivery (143–144)
;=======================================================================

;-----------------------------------------------------------------------
; sys_sigaction (143) — install a user-space handler for a signal
;
;   In : EBX = signal number (0..31)
;        ECX = new handler: SIG_DFL(0), SIG_IGN(1), or user fn address
;        EDX = pointer to dword to receive old handler (0 = don't return it)
;   Out: EAX = 0 on success, -1 on error
;
; Allocates a 128-byte PMM page (32 dword entries) on first call;
; stores it in TCB_SIG_HAND.  SIGKILL and SIGSTOP cannot be caught.
;-----------------------------------------------------------------------
sys_sigaction:
        pushad
        ; Validate signal number. The compare must be UNSIGNED: a negative EBX
        ; (e.g. 0xFFFFFFFF) passed the old signed 'jge', and since the handler
        ; table is indexed as [table + ebx*4] that gave a 32-bit kernel write
        ; at an attacker-chosen offset *below* the table.
        cmp ebx, NUM_SIGNALS
        jae .sa_fail
        ; SIGKILL (9) cannot be caught or ignored
        cmp ebx, SIGKILL
        je  .sa_fail

        ; Find running task
        call sched_get_current_task     ; EAX = TCB ptr (or 0 if none)
        test eax, eax
        jz  .sa_fail
        mov edi, eax                    ; EDI = TCB

        ; Allocate handler table on first use
        mov esi, [edi + TCB_SIG_HAND]
        test esi, esi
        jnz .sa_have_table

        ; Allocate one 4 KB page for the 32-entry handler table
        call pmm_alloc_page
        test eax, eax
        jz  .sa_fail
        mov esi, eax
        mov [edi + TCB_SIG_HAND], esi

        ; Zero-initialise (all SIG_DFL)
        ; ECX holds the handler argument and rep stosd uses it as the count, so
        ; it must be saved: without this the first sigaction call on a task
        ; wrote SIG_DFL instead of the handler (the table is only allocated
        ; once, so only the very first handler of each task was lost).
        push ecx
        push edi
        mov edi, esi
        xor eax, eax
        mov ecx, 4096 / 4
        rep stosd
        pop edi
        pop ecx

.sa_have_table:
        ; Optionally return old handler
        test edx, edx
        jz  .sa_no_old
        mov eax, edx
        call validate_user_ptr
        jc  .sa_fail
        mov eax, [esi + ebx*4]
        mov [edx], eax
.sa_no_old:
        ; Write new handler
        mov [esi + ebx*4], ecx

        mov dword [esp + 28], 0
        popad
        iretd
.sa_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_sigreturn (144) — return from a user-space signal handler
;
;   No arguments.  Restores the pre-signal CPU state from the signal
;   frame that sched_deliver_signals built on the user stack.
;
;   Signal frame layout (base = user_esp3 - 4 at time of int 0x80):
;     [base + 0]  = return_address (not used — int 0x80 return is here)
;     [base + 4]  = signum (already consumed)
;     [base + 8]  = saved_eip
;     [base + 12] = saved_eflags
;     [base + 16] = saved_old_esp3
;     [base + 20] = saved_sig_mask
;
;   When the handler "ret"s, ESP becomes frame_base + 4. Then the stub
;   executes "int 0x80"; user ESP3 is still frame_base + 4.
;   So: frame_base = user_esp3 - 4
;-----------------------------------------------------------------------
sys_sigreturn:
        ; On entry (ring-3 → ring-0 transition, NO pushad done here):
        ;   [esp+0]  = saved EIP3  (inside stub: address of "int 0x80" + 2)
        ;   [esp+4]  = saved CS3
        ;   [esp+8]  = saved EFLAGS
        ;   [esp+12] = saved ESP3
        ;   [esp+16] = saved SS3
        ;
        ; user_esp3 = [esp+12]
        ; frame_base = user_esp3 - 4
        ; saved_eip      at [frame_base + 8]  = [user_esp3 + 4]
        ; saved_eflags   at [frame_base + 12] = [user_esp3 + 8]
        ; saved_old_esp3 at [frame_base + 16] = [user_esp3 + 12]
        ; saved_sig_mask at [frame_base + 20] = [user_esp3 + 16]

        push eax
        push ecx
        push edx

        ; user_esp3 in EDX
        mov edx, [esp + 12 + 12]        ; [esp+12] adjusted for 3 pushes (+12)

        ; Validate: user_esp3 must be a valid user pointer
        mov eax, edx
        call validate_user_ptr
        jc  .sr_bad

        ; Read saved context from signal frame on user stack
        mov eax, [edx + 4]              ; saved_eip
        mov ecx, [edx + 8]              ; saved_eflags
        ; Sanitise EFLAGS before it goes back into the iretd frame. The value
        ; comes from a user-writable signal frame, so restoring it verbatim
        ; let a handler return with IOPL=3 (direct in/out to every port) or
        ; VM=1 (virtual-8086). Keep only the user-legal arithmetic/status
        ; flags, and force IF set — ring 3 cannot execute cli, so a handler
        ; must not be able to leave interrupts disabled either.
        and ecx, EFLAGS_USER_MASK
        or  ecx, 0x200                  ; IF = 1

        ; Restore EIP3, EFLAGS, ESP3 in the iretd frame
        ; iretd frame (3 pushes above our entry → offset 12):
        mov [esp + 0  + 12], eax        ; EIP3
        mov [esp + 8  + 12], ecx        ; EFLAGS
        mov eax, [edx + 12]             ; saved_old_esp3
        mov [esp + 12 + 12], eax        ; ESP3

        ; Restore saved signal mask — required by POSIX after sigsuspend and
        ; for any per-call mask installed at signal delivery time.
        push ebx
        mov eax, [edx + 16]             ; saved_sig_mask
        mov ebx, [task_current]
        cmp ebx, MAX_TASKS
        jae .sr_mask_skip               ; no valid RUNNING index — skip
        imul ebx, TCB_SIZE
        add ebx, task_table
        mov [ebx + TCB_SIG_MASK], eax
.sr_mask_skip:
        pop ebx

        pop edx
        pop ecx
        pop eax
        iretd

.sr_bad:
        pop edx
        pop ecx
        pop eax
        iretd

;=======================================================================
; v12.0 POSIX compliance syscall implementations (145–180)
;=======================================================================

;-----------------------------------------------------------------------
; sys_fstat (145) — stat an open file descriptor
;   In : EBX = fd, ECX = stat_buf ptr
;   Out: EAX = 0 / -1
; stat_buf layout (same as sys_stat): [0]=size [4]=type [8]=mtime
;-----------------------------------------------------------------------

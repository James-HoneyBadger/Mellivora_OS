sys_exit:
        ; First check if this is a background task exiting
        pushad
        mov edi, task_table
        xor edx, edx
.exit_find_task:
        cmp edx, MAX_TASKS
        jge .exit_is_fg
        cmp dword [edi + TCB_STATE], TASK_RUNNING
        je .exit_check_bg
        add edi, TCB_SIZE
        inc edx
        jmp .exit_find_task
.exit_check_bg:
        test dword [edi + TCB_EXIT_CODE], 0x80000000
        jnz .exit_is_bg
        ; A forked child must stay a zombie for waitpid and switch to its
        ; parent, not return to the shell. Only shell-launched tasks have
        ; the -1 "no parent" sentinel. A thread inherits its group's parent, so
        ; exit() in a thread of a foreground program takes the foreground path -
        ; which is right, because sched_exit_task ends the whole group and the
        ; console is free again.
        cmp dword [edi + TCB_PPID], -1
        jne .exit_is_child
        jmp .exit_is_fg

.exit_is_bg:
        ; v12.2: Save real exit code (EBX) before EBX is clobbered by page-free ops
        mov [bg_exit_code], ebx

        ; Background task exit: free its program memory + stack, then switch away
        mov eax, [edi + TCB_EXIT_CODE]
        and eax, 0x7FFFFFFF             ; Clear bg flag → page number
        shl eax, 12                     ; Convert page# to physical address
        push eax                        ; Save prog base for free
        ; Free the background program image. Copy-on-write aware: a child that
        ; forked from this task may still be running the same frames. The user
        ; stack is released by sched_exit_task, which every task goes through.
        pop eax
        mov ecx, BG_PROG_PAGES
        call cow_release_range
        ; Leave the dying task's kernel stack before sched_exit_task releases it.
        mov esp, KERNEL_STACK
        ; Remove from scheduler
        call sched_exit_task
        ; Switch to another ready task (or fall back to shell_main)
        ; This call does NOT return
        call sched_force_switch
        ; If sched_force_switch returns somehow, fall through to shell_main

.exit_is_child:
        ; Forked child: become a zombie, wake the parent, and switch to it.
        ; Use the shared kernel stack before sched_exit_task frees this one.
        mov esp, KERNEL_STACK
        mov [bg_exit_code], ebx
        call sched_exit_task
        call sched_force_switch
        ; If no task is ready, sched_force_switch returns to shell_main.

.exit_is_fg:
        ; Remember which task is leaving before sched_exit_task clears the TCB.
        mov dword [.exit_fg_pgid], -1
        call sched_get_current_task
        test eax, eax
        jz .exit_no_pgid
        mov ecx, [eax + TCB_PGID]
        mov [.exit_fg_pgid], ecx
.exit_no_pgid:
        popad
        call shell_finish_redirection
        ; Save program return code (EBX) for shell inspection
        mov [program_exit_code], ebx
        mov [shell_last_status], ebx
        ; Clear running flag
        mov byte [program_running], 0
        ; Reset color so shell doesn't inherit program's color
        call vga_end_program_color
        call vga_reset_color
        ; Ensure interrupts are enabled for the shell
        sti

        ; Release the foreground task, if this exit came from one. The legacy
        ; direct-IRET launch path has no TCB; sched_exit_task is a no-op then.
        ; Switch to the shared kernel stack first so freeing the task's kernel
        ; stack cannot pull the floor out from under this code.
        mov esp, KERNEL_STACK
        mov [bg_exit_code], ebx
        call sched_exit_task
        call sched_restore_shell_fds
        xor eax, eax
        call sched_apply_cr3
        mov dword [tss_struct + 4], KERNEL_STACK
        ; Release the console group only if this task owned it. A launcher
        ; that handed the group to the app it spawned must not clear it (see
        ; sys_tcsetpgrp).
        mov eax, [.exit_fg_pgid]
        cmp dword [tty_fg_pgid], eax
        jne .exit_keep_fg
        mov dword [tty_fg_pgid], -1
.exit_keep_fg:
        jmp shell_main
.exit_fg_pgid: dd -1

sys_putchar:
        push ebx
        mov al, bl
        call vga_putchar
        pop ebx
        xor eax, eax
        iretd

sys_getchar:
        push ebx
        call kb_getchar
        movzx eax, al
        pop ebx
        iretd

sys_print:
        ; Copy the string into kernel scratch first, bounded, so a pointer near
        ; the end of its mapping cannot make the kernel fault while it scans for
        ; the NUL terminator.
        mov eax, ebx
        mov edi, temp_line_buf
        mov ecx, LINE_BUFFER_SIZE
        call copy_user_string
        jc .sp_bad
        push esi
        mov esi, temp_line_buf
        call vga_print
        mov esi, temp_line_buf
        call serial_print
        pop esi
        xor eax, eax
        iretd
.sp_bad:
        mov eax, -1
        iretd

sys_read_key:
        push ebx
        call kb_pollchar
        movzx eax, al
        pop ebx
        iretd

sys_clear:
        call vga_clear
        xor eax, eax
        iretd

; EBX = attribute byte; bit 8 (SETCOLOR_PERSIST) makes it the shell's colour.
; Without the bit the colour lasts until the program exits: the shell keeps the
; colour it had at launch (vga_end_program_color), so a coloured game or
; banner does not leave the prompt painted in its last colour.
SETCOLOR_PERSIST equ 0x100

sys_setcolor:
        mov [vga_color], bl
        mov [default_color], bl
        test ebx, SETCOLOR_PERSIST
        jz .ssc_done
        mov byte [prog_color_persist], 1
.ssc_done:
        xor eax, eax
        iretd

sys_setcursor:
        push edx
        mov eax, ebx            ; X
        mov edx, ecx            ; Y
        call vga_set_cursor
        pop edx
        xor eax, eax
        iretd

sys_gettime:
        mov eax, [tick_count]
        iretd

; sys_sleep removed — v3.0 blocking implementation is in sched.inc

sys_exec_call:
        ; EBX = pointer to a command line in user memory
        ; (first token = program name/path, remainder = arguments)
        ; Note: on success, this never returns (IRETs into the new program)
        ; On failure (program not found), EAX = -1

        ; Copy the command line into kernel scratch first, bounded: the parser
        ; scans for NUL in kernel mode, so a pointer at the end of a mapping
        ; must not be passed straight through.
        mov eax, ebx
        mov edi, temp_line_buf
        mov ecx, LINE_BUFFER_SIZE
        call copy_user_string
        jc .exec_bad_ptr

        push esi
        mov esi, temp_line_buf
        call exec_kernel_line
        pop esi
        jc .exec_fail
        xor eax, eax
        iretd
.exec_fail:
        mov byte [parent_active], 0
        mov eax, -1
        iretd
.exec_bad_ptr:
        mov eax, -1
        iretd

;-----------------------------------------------------------------------
; exec_kernel_line — replace the current image with a program
;   In : ESI = NUL-terminated command line in KERNEL memory
;   Out: CF=0 → never returns (IRETs into the new program)
;        CF=1 → nothing was loaded; caller reports -1
;
; SYS_EXEC and SYS_EXECVE both funnel through here so the parent bookkeeping
; and the exec-time address-space isolation are applied exactly once.
;-----------------------------------------------------------------------
exec_kernel_line:
        push esi
        call sched_get_current_task
        test eax, eax
        jnz .ekl_have_task

        ; Save the current program as parent for return-after-child-exit.
        ; Only needed when the exec'ing program has no TCB (the legacy
        ; direct-IRET launch path): then the shell must relaunch it. A real
        ; task survives its own exec, so it must NOT be relaunched by the
        ; shell - that would run the parent a second time with no arguments.
        push esi
        push edi
        push ecx
        mov esi, prog_name_buf
        mov edi, parent_prog_name
        mov ecx, 256
        cld
        rep movsb
        mov byte [parent_active], 1
        pop ecx
        pop edi
        pop esi
        jmp .ekl_shared_window

.ekl_have_task:
        ; exec replaces the address space: the old image's mmap areas go away
        ; with it (POSIX semantics), and their frames are dropped through the
        ; reference counts in case a fork relative still shares them.
        mov ecx, [eax + TCB_TGID]
        mov eax, [eax + TCB_CR3]
        test eax, eax
        jz .ekl_no_vm
        call vm_release_all
.ekl_no_vm:
        ; Give the exec'ing task a private copy of the program window before the
        ; loader writes the new image there. Every address space otherwise maps
        ; PROGRAM_BASE to the same frames, so a child's exec would overwrite the
        ; code its parent is still running.
        call paging_isolate_program_window
        test eax, eax
        js .ekl_fail                ; no private window → refuse rather than
                                    ; let the loader clobber another process
.ekl_shared_window:
        pop esi                     ; command line
        call cmd_exec_program       ; CF=1 when the program is not found
        jc .ekl_fail_return
        clc
        ret
.ekl_fail:
        pop esi
.ekl_fail_return:
        stc
        ret

;-----------------------------------------------------------------------
; SYS_EXECVE (182) — replace the current image with path + argv
;   In : EBX = path (user string)
;        ECX = argv (user array of char*, NULL-terminated) or 0
;        EDX = envp (accepted for POSIX shape; the environment is global)
;   Out: does not return on success; EAX = -1 on failure
;
; The loader takes a single command line, so argv is flattened into
; "<path> arg1 arg2 ...". argv[0] is the program name the loader already has,
; so it is skipped and argv[1..] are appended in order.
;-----------------------------------------------------------------------
EXECVE_MAX_PATH  equ 200        ; path bytes accepted (buffer is 512)
EXECVE_MAX_ARG   equ 63         ; bytes copied from one argument
EXECVE_MAX_ARGS  equ 32         ; argv entries scanned

sys_execve:
        pushad
        mov [.sev_argv], ecx

        ; --- validate and copy the path ---
        mov eax, ebx
        call validate_user_ptr
        jc .sev_fail
        mov edi, program_args_buf
        mov esi, ebx
        mov ecx, EXECVE_MAX_PATH
.sev_path:
        lodsb
        stosb
        test al, al
        jz .sev_path_ok
        loop .sev_path
        jmp .sev_fail                   ; path too long
.sev_path_ok:
        dec edi                         ; drop the NUL; arguments follow

        ; --- append argv[1..] ---
        mov esi, [.sev_argv]
        test esi, esi
        jz .sev_run
        add esi, 4                      ; argv[0] is the path itself
        mov dword [.sev_left], EXECVE_MAX_ARGS - 1

.sev_loop:
        mov eax, esi
        mov ecx, 4
        call user_range_ok              ; don't read past the user area
        jc .sev_fail
        mov eax, [esi]
        test eax, eax
        jz .sev_run                     ; NULL terminator
        add esi, 4
        mov [.sev_argv], esi            ; remember the cursor
        mov [.sev_str], eax

        ; separator
        cmp edi, program_args_buf + 511
        jae .sev_run
        mov byte [edi], ' '
        inc edi

        ; copy this argument, bounded both by its own length and the buffer
        mov esi, [.sev_str]
        mov ecx, EXECVE_MAX_ARG
.sev_copy:
        cmp edi, program_args_buf + 511
        jae .sev_run
        lodsb
        test al, al
        jz .sev_arg_done
        stosb
        dec ecx
        jnz .sev_copy
        ; argument longer than the cap: keep the prefix, skip the remainder
.sev_arg_done:
        mov esi, [.sev_argv]
        dec dword [.sev_left]
        jnz .sev_loop

.sev_run:
        mov byte [edi], 0
        ; exec replaces the image in the process, so the process's other threads
        ; cannot outlive it: they would wake up in an image they were never
        ; built for. POSIX says the same thing, in the same order.
        call sched_get_current_task
        test eax, eax
        jz .sev_exec
        mov edi, eax
        call sched_kill_group_mates
.sev_exec:
        mov esi, program_args_buf
        call exec_kernel_line
        jc .sev_fail
        ; success never returns; if it somehow did, report success
        xor eax, eax
        mov [esp + 28], eax
        popad
        iretd

.sev_fail:
        mov dword [esp + 28], -1
        popad
        iretd

.sev_argv: dd 0
.sev_left: dd 0
.sev_str:  dd 0

;---------------------------------------
; SYS_DELETE (9): Delete a file by virtual path
; EBX = pointer to filename/path string
; Returns: EAX = 0 on success, -1 on error
;---------------------------------------
sys_delete:
        push esi
        push edi
        mov eax, ebx
        call validate_user_ptr
        jc .sdel_bad
        ; Route through VFS: lets /tmp/* hit tmpfs, / hits HBFS, etc.
        call vfs_unlink         ; EBX=path -> EAX=0 or -1
        pop edi
        pop esi
        iretd
.sdel_bad:
        pop edi
        pop esi
        mov eax, -1
        iretd

;---------------------------------------
; SYS_STAT (11): Get file information via VFS
; EBX = pointer to filename string, ECX = optional stat_buf pointer (0=skip)
; Returns: EAX = 0 on success (stat_buf filled), or file size for legacy callers;          ECX = block count (HBFS only, 0 otherwise)
;---------------------------------------
sys_stat:
        push esi
        push edi

        ; The path is dereferenced by the VFS, so check it first.
        mov eax, ebx
        call validate_user_ptr
        jc  .stat_not_found

        ; A non-NULL stat buffer is written by the backend; validate its
        ; 12-byte layout (size, type, mtime) before calling into it.
        test ecx, ecx
        jz  .stat_no_buf
        mov eax, ecx
        push ecx
        mov ecx, 12
        call user_range_ok
        pop ecx
        jc  .stat_not_found
.stat_no_buf:

        ; Try VFS stat first (routes to the right backend)
        ; vfs_route(EBX=path) → EAX = mount entry
        call vfs_route
        test eax, eax
        jz  .stat_fallback

        push eax                ; save mount entry
        ; If caller passed a stat_buf (ECX != 0), use VFS stat
        test ecx, ecx
        jz  .stat_hbfs_legacy

        ; Call backend stat_fn: EBX=path, ECX=stat_buf
        mov  edi, eax           ; mount entry
        call [edi + VFS_MT_STAT]
        pop  edi                ; discard saved mount entry
        pop  edi
        pop  esi
        iretd

.stat_hbfs_legacy:
        ; Legacy HBFS path: return file size in EAX, block count in ECX
        pop  eax                ; discard saved mount entry
.stat_fallback:
        mov esi, ebx
        call hbfs_find_file_global
        jc .stat_not_found
        mov eax, [edi + DIRENT_SIZE]
        mov ecx, [edi + DIRENT_BLOCK_COUNT]
        cmp dword [hbfs_find_file_global.gff_moved], 1
        jne .stat_no_restore
        call gff_restore_cwd
.stat_no_restore:
        pop edi
        pop esi
        iretd
.stat_not_found:
        pop edi
        pop esi
        mov eax, -1
        xor ecx, ecx
        iretd

;---------------------------------------
; SYS_MALLOC (19): allocate zeroed user memory
; EBX = size in bytes
; Returns: EAX = pointer (0 on failure)
;
; The block is an anonymous demand-zero area in the demand zone. Nothing is
; allocated until the program touches a page, the program never learns a
; physical address (the old implementation mapped raw PMM pages at their
; identity addresses), and SYS_FREE gives the frames back to the allocator.
; Fresh pages read as zero, so a program can never observe another one's
; discarded data.
;---------------------------------------

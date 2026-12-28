;=======================================================================
; sched.inc - Preemptive task scheduler
;
; Provides TCB management, priority-based scheduling, SYS_YIELD, and
; preemptive time-slicing via the PIT timer (100 Hz).
;
; The PIT IRQ handler (irq_timer in isr.inc) counts ticks per task.
; When the quantum expires, the current ring-3 task is preempted
; and the highest-priority READY task runs.  Programs can also call
; SYS_YIELD for cooperative yielding.
;
; v4.0: Priority-based scheduling (4 levels),
;       task names, signal delivery, process groups.
; v5.0: Max task count raised to 128.
;=======================================================================

; Task states
TASK_FREE    equ 0
TASK_READY   equ 1
TASK_RUNNING equ 2
TASK_BLOCKED equ 3          ; Blocked (sleeping / waiting on I/O)
TASK_STOPPED equ 4          ; v4.0: Stopped by signal (SIGTSTP / Ctrl+Z)
TASK_ZOMBIE  equ 5          ; v5.0: Exited, exit code not yet reaped

; Priority levels (v4.0)
PRIO_HIGH    equ 0           ; System tasks, real-time — 4x quantum
PRIO_NORMAL  equ 1           ; Default for user programs — 2x quantum
PRIO_LOW     equ 2           ; Background tasks — 1x quantum
PRIO_IDLE    equ 3           ; Idle tasks — only run when nothing else ready

; Preemptive scheduling quantum (in PIT ticks, 100 Hz)
; Base quantum = 5 ticks (50 ms); scaled by priority
SCHED_QUANTUM_BASE equ 5
SCHED_QUANTUM equ 10          ; Kept for backward compat (NORMAL = 2x base)

; Signal disposition sentinels (v11.0)
SIG_DFL      equ 0            ; Default action for a signal
SIG_IGN      equ 1            ; Ignore this signal

; Signal numbers (v4.0)
SIGINT       equ 2            ; Interrupt (Ctrl+C)
SIGKILL      equ 9            ; Kill (non-catchable)
SIGUSR1      equ 10           ; User-defined 1
SIGUSR2      equ 12           ; User-defined 2
SIGALRM      equ 14           ; Timer alarm
SIGTERM      equ 15           ; Termination request
SIGCHLD      equ 17           ; Child process terminated
SIGTSTP      equ 20           ; Terminal stop (Ctrl+Z)
SIGCONT      equ 25           ; Continue stopped process
NUM_SIGNALS  equ 32           ; Total signal bits

; TCB field offsets (64 bytes per entry — v4.0 expanded)
TCB_ESP      equ 0          ; Saved kernel-mode ESP (pushad+iretd frame)
TCB_STATE    equ 4          ; Task state (FREE / READY / RUNNING / BLOCKED / STOPPED)
TCB_KSTACK   equ 8          ; Kernel stack top (for TSS ESP0)
TCB_USTACK   equ 12         ; User-mode stack top
TCB_ENTRY    equ 16         ; Program entry point
TCB_PID      equ 20         ; Task ID
TCB_PRIORITY equ 24         ; Priority level (PRIO_HIGH..PRIO_IDLE)
TCB_WAKEUP   equ 28         ; Wakeup tick count (for sys_sleep)
TCB_NAME     equ 32         ; Task name (16 bytes, null-terminated)
TCB_SIG_PEND equ 48         ; Pending signal bitmask (32 bits)
TCB_SIG_MASK equ 52         ; Signal mask (blocked signals, 32 bits)
TCB_PGID     equ 56         ; Process group ID (v4.0)
TCB_EXIT_CODE equ 60        ; Exit code (v4.0)
TCB_BRK      equ 64         ; Program break address (for sbrk)
TCB_PPID     equ 68         ; v9.0: Parent PID (-1 = no parent / shell)
TCB_UID      equ 72         ; v10: Real user ID (0 = root)
TCB_GID      equ 76         ; v10: Real group ID (0 = root)
TCB_ALARM    equ 80         ; v10: Alarm deadline (PIT tick; 0 = no alarm)
TCB_SIG_HAND equ 84         ; v11: Pointer to 32-dword signal handler table (0 = not allocated)
; --- v12.0 POSIX extensions ---
TCB_EUID     equ 88         ; v12: Effective user ID
TCB_EGID     equ 92         ; v12: Effective group ID
TCB_SID      equ 96         ; v12: Session ID (0 = unset)
TCB_UMASK    equ 100        ; v12: File creation mask (default 0022)
TCB_ITIMER_VAL  equ 104     ; v12: ITIMER_REAL countdown (ticks; 0 = disarmed)
TCB_ITIMER_INT  equ 108     ; v12: ITIMER_REAL reload interval (ticks; 0 = one-shot)
TCB_SAVED_MASK  equ 112     ; v12: Signal mask saved for sigsuspend restore
TCB_WAIT_PID    equ 116     ; v12: PID being waited on (0 = not waiting); for sys_waitpid block
TCB_FD_TABLE_PTR equ 120    ; v12: Physical/virtual address of per-task fd table page (0 = not alloc)
TCB_ERRNO       equ 124     ; v12: Per-task errno value
TCB_CR3         equ 128     ; v13: Physical address of this task's page directory
; M1: the executive's per-process state. A process object wraps this TCB and
; points back at it; the address space, the token and the handle table are
; what a process *is* in this wave, and each lives where its hot path reads it.
; The floating-point and vector image starts at 144 so it is 16-byte aligned
; relative to a 16-aligned TCB, which is what fxsave requires.
TCB_FPU_AREA    equ 144     ; fxsave image: x87, MXCSR, XMM0-15
FPU_AREA_SIZE   equ 512     ; fxsave writes 512 bytes and needs 16-byte
                            ; alignment, which TCB_FPU_AREA's 144 gives on a
                            ; 16-aligned TCB

; M1: the executive's per-process state, after the floating-point image so the
; offset the FPU code has always used does not move.
TCB_HANDLES     equ 656     ; M1: handle table entries (0 = none allocated)
TCB_HCAP        equ 660     ; M1: entries the table can hold
TCB_HCOUNT      equ 664     ; M1: live handles, for accounting and leaks
TCB_TOKEN       equ 668     ; M1: this process's token object (0 = kernel)
TCB_WAITOBJ     equ 672     ; M1: object this task is blocked on (0 = none)
TCB_WAITRES     equ 676     ; M1: result to deliver when the wait completes
TCB_WAITKIND    equ 680     ; M1: WAITK_* — one, any or all
TCB_WAITR       equ 684     ; M1: wait reason, for a hung-system report
TCB_PROCOBJ     equ 688     ; M1: the process object wrapping this TCB
TCB_WAITSET     equ 692     ; M1: this task's wait set (allocated on first use)
TCB_SVC         equ 696     ; M4: the service record this task runs (-1 = none)
TCB_SESS        equ 700     ; M4: the logon session this task belongs to

; M5: threads. A task is a thread; the first thread of a process is its leader,
; and every thread names the leader in TCB_TGID. getpid() answers with the
; group, waitpid() still names one thread, and the shared state - the address
; space, the fd page, the handle table, the vm areas - is reached through the
; group so that a thread can map and unmap without a table of its own.
TCB_TGID        equ 704     ; thread group: the PID of the first thread
; The thread-local view: one entry per module that declared a TLS directory.
; The block a module reads through its base slot is per thread, but that slot
; lives in the image, which the whole group shares - so the value in it is only
; true for the thread that is running. Each entry remembers what to write
; (slot and block) and what the block was copied from (template and size), so
; the scheduler can install the incoming thread's view on every switch and a
; new thread can be given blocks of its own without asking the loader again.
TCB_TLS_COUNT   equ 708     ; entries used in TCB_TLS_VIEW
; The lowest block address given out in this thread group. Blocks come down from
; the top of the demand zone, and the group shares one address space, so the
; next block a *thread* takes must start below the last one its process took -
; this is that number, kept in the leader's TCB.
TCB_TLS_TOP     equ 712
TCB_TLS_VIEW    equ 716     ; TLS_VIEW_MAX entries of TLS_VIEW_SIZE bytes
TLS_VIEW_MAX    equ 5       ; the program itself plus LIB_MAX_MODULES libraries
TLS_VIEW_SIZE   equ 16      ; {slot address, block address, template, size}

; What a program can do to a thread after it exists (EXEC.md section 6): detach
; it so nobody has to join it, cancel it as a request it observes, and set the
; priority the run queue already orders by.
TFLAG_DETACHED  equ 1       ; no status is kept: the TCB is recycled at exit
TFLAG_CANCEL    equ 2       ; a cancel has been requested and not yet observed
TCB_TFLAGS      equ 800

TCB_SIZE        equ 816     ; 716 + 5 x 16 = 796, then the flags, to 16 for fxsave


MAX_TASKS    equ 128         ; v5.0: Doubled from 64

;-----------------------------------------------------------------------
; sched_swap_fd_tables  — save outgoing task's fd view, load incoming's
;
;  Call at every context switch BEFORE updating esp.
;  EDI = outgoing TCB ptr  (0 = outgoing is the shell)
;  EBX = incoming TCB ptr  (0 = incoming is the shell)
;
;  Preserves ALL registers.
;-----------------------------------------------------------------------
sched_swap_fd_tables:
        pushad

        ; --- Save the live view into the outgoing task's private page ---
        cmp edi, 0
        je .sft_save_shell          ; outgoing is the shell

        mov eax, [edi + TCB_FD_TABLE_PTR]
        test eax, eax
        jz .sft_load                ; no private page — skip save
        ; The page layout is legacy fd table first, then the VFD table, so two
        ; consecutive movsd runs fill it without recomputing destinations.
        push edi
        mov edi, eax                ; dest = private page
        mov esi, fd_table
        mov ecx, (FD_MAX * FD_ENTRY_SIZE) / 4
        cld
        rep movsd
        mov esi, vfs_fd_table
        mov ecx, FD_PAGE_VFD_BYTES / 4
        rep movsd
        pop edi
        jmp .sft_load

.sft_save_shell:
        ; outgoing is shell — save to the shell's copies
        push edi
        mov edi, shell_fd_table
        mov esi, fd_table
        mov ecx, (FD_MAX * FD_ENTRY_SIZE) / 4
        cld
        rep movsd
        mov edi, shell_vfd_table
        mov esi, vfs_fd_table
        mov ecx, FD_PAGE_VFD_BYTES / 4
        rep movsd
        pop edi

.sft_load:
        ; --- Load incoming task's private copy into the live tables ---
        cmp ebx, 0
        je .sft_load_shell          ; incoming is the shell

        mov eax, [ebx + TCB_FD_TABLE_PTR]
        test eax, eax
        jz .sft_done                ; no private page — leave global as-is
        mov esi, eax
        mov edi, fd_table
        mov ecx, (FD_MAX * FD_ENTRY_SIZE) / 4
        cld
        rep movsd
        mov edi, vfs_fd_table
        mov ecx, FD_PAGE_VFD_BYTES / 4
        rep movsd
        jmp .sft_done

.sft_load_shell:
        mov esi, shell_fd_table
        mov edi, fd_table
        mov ecx, (FD_MAX * FD_ENTRY_SIZE) / 4
        cld
        rep movsd
        mov esi, shell_vfd_table
        mov edi, vfs_fd_table
        mov ecx, FD_PAGE_VFD_BYTES / 4
        rep movsd

.sft_done:
        popad
        ret

;-----------------------------------------------------------------------
; Per-task x87 and SSE state
;
; The x87 register stack and the XMM registers belong to the CPU, not to a
; task: two programs doing floating point or vector work corrupt each other
; unless every switch swaps the state with the task. Each TCB therefore
; carries an image, and every switch path calls sched_swap_fpu with the same
; (outgoing, incoming) convention as sched_swap_fd_tables. TCB pointer 0 means
; the shell, which owns the console between jobs and gets its own image for
; the same reason.
;
; One save format, one image slot: the whole 512 bytes are saved with
; fxsave/fxrstor, which covers x87, MXCSR and XMM0-15. There is no x87-only
; path left to disagree with it - the kernel does not boot on a processor
; without FXSR (cpu.inc refuses it), so the format is a property of the build
; rather than of the machine.
;-----------------------------------------------------------------------
sched_fpu_save:                 ; In: EDI = TCB, or 0 for the shell
        push eax
        cmp edi, 0
        je .save_shell
        lea eax, [edi + TCB_FPU_AREA]
        jmp .save
.save_shell:
        mov eax, fpu_shell_area
.save:
        fxsave [eax]            ; 512 bytes: x87, MXCSR, XMM0-15
        pop eax
        ret

sched_fpu_load:                 ; In: EBX = TCB, or 0 for the shell
        push eax
        cmp ebx, 0
        je .load_shell
        lea eax, [ebx + TCB_FPU_AREA]
        jmp .load
.load_shell:
        mov eax, fpu_shell_area
.load:
        fxrstor [eax]
        pop eax
        ret


sched_swap_fpu:                 ; In: EDI = outgoing, EBX = incoming (0 = shell)
        pushad
        call sched_fpu_save
        call sched_fpu_load
        popad
        ret

;-----------------------------------------------------------------------
; fpu_selftest - does the per-task image really carry x87 and SSE state?
;
; The switch paths call sched_swap_fpu, but "the scheduler calls it" is not
; the same claim as "the state comes back". This builds two different
; register states, saves each into an image, disturbs the live registers, and
; requires each load to bring back exactly what was saved - both the x87 stack
; and, where the CPU has it, XMM0 through fxsave/fxrstor.
;
; Prints FPU_SELFTEST_OK or FPU_SELFTEST_FAIL on COM1 and runs once at boot.
;
; The two images are stand-in TCBs: sched_fpu_save/load address the image at
; TCB_FPU_AREA past the pointer, so the pointer handed in is the image minus
; that offset. Nothing else in a TCB is touched.
;-----------------------------------------------------------------------
FPU_SELFTEST_A   equ 0xB1670001
FPU_SELFTEST_B   equ 0xB1670002

FPU_SELFTEST_OK    equ 0
FPU_SELFTEST_BAD   equ 1

fpu_selftest:
        pushad

        ;--- state A: x87 st0 = A, XMM0 = A ---
        fninit
        mov  eax, FPU_SELFTEST_A
        mov  [fpu_selftest_vec], eax
        mov  [fpu_selftest_int], eax
        fild dword [fpu_selftest_int]
        movaps xmm0, [fpu_selftest_vec]
        mov  edi, fpu_selftest_image_a - TCB_FPU_AREA
        call sched_fpu_save

        ;--- state B: x87 st0 = B, XMM0 = B ---
        fninit
        mov  eax, FPU_SELFTEST_B
        mov  [fpu_selftest_vec], eax
        mov  [fpu_selftest_int], eax
        fild dword [fpu_selftest_int]
        movaps xmm0, [fpu_selftest_vec]
        mov  edi, fpu_selftest_image_b - TCB_FPU_AREA
        call sched_fpu_save

        ;--- disturb everything, then load A back ---
        fninit
        xor  eax, eax
        movaps xmm0, [fpu_selftest_zero]
        mov  ebx, fpu_selftest_image_a - TCB_FPU_AREA
        call sched_fpu_load
        call fpu_selftest_check
        jc   .fs_fail

        ;--- load B back ---
        mov  ebx, fpu_selftest_image_b - TCB_FPU_AREA
        call sched_fpu_load
        call fpu_selftest_check_b
        jc   .fs_fail

        mov  ebx, FPU_SELFTEST_OK
        jmp  .fs_done
.fs_fail:
        mov  ebx, FPU_SELFTEST_BAD
        jmp  .fs_done
.fs_done:
        mov  [esp + 28], ebx        ; popad's saved EAX slot: the status
        popad
        ret

;---------------------------------------
; fpu_selftest_boot - run the round trip once, and say so on COM1
;
; Prints the verdict either way. It used to stay quiet on success, which was
; fine while the whole path was optional (a 486 had nothing to carry); now that
; every switch depends on the image, a boot log that does not mention it cannot
; tell "passed" from "never ran", and the boot gate requires the line.
;---------------------------------------
fpu_selftest_boot:
        pushad
        call fpu_selftest
        cmp  eax, FPU_SELFTEST_OK
        jne  .fsb_fail
        mov  esi, fpu_selftest_ok_msg
        call serial_print
        jmp  .fsb_done
.fsb_fail:
        mov  esi, fpu_selftest_fail_msg
        call serial_print
.fsb_done:
        popad
        ret

; Read the live state back and compare it with what state A held.
;   Out: CF set on mismatch
fpu_selftest_check:
        pushad
        mov  eax, FPU_SELFTEST_A
        jmp  fpu_selftest_compare

fpu_selftest_check_b:
        pushad
        mov  eax, FPU_SELFTEST_B

fpu_selftest_compare:
        mov  [fpu_selftest_expect], eax
        fistp dword [fpu_selftest_got_int]
        mov  eax, [fpu_selftest_got_int]
        cmp  eax, [fpu_selftest_expect]
        jne  .fc_bad
        movaps [fpu_selftest_got_vec], xmm0
        mov  eax, [fpu_selftest_got_vec]
        cmp  eax, [fpu_selftest_expect]
        jne  .fc_bad
        clc                             ; popad leaves the flags alone, so the
        popad                           ; answer travels back in CF
        ret
.fc_bad:
        stc
        popad
        ret

;---------------------------------------
; sched_fpu_report - run the round trip and print the verdict on the console
;   This is the `fpu` command: the boot path reports a failure and stays quiet
;   otherwise, because a boot line nobody typed is a boot line nobody reads.
;---------------------------------------
sched_fpu_report:
        pushad
        call fpu_selftest
        test eax, eax
        jnz .sfr_fail
        mov  esi, fpu_selftest_ok_msg
        call vga_print
        jmp  .sfr_done
.sfr_fail:
        mov  esi, fpu_selftest_fail_msg
        call vga_print
.sfr_done:
        popad
        ret

fpu_selftest_ok_msg:    db "FPU_SELFTEST_OK", 10, 0
fpu_selftest_fail_msg:  db "FPU_SELFTEST_FAIL", 10, 0

;---------------------------------------
; sched_init - Initialize the scheduler
; Clears the task table. No tasks are
; created — the shell is not a task.
;---------------------------------------
sched_init:
        pushad
        ; Zero out the task table
        mov edi, task_table
        xor eax, eax
        mov ecx, (MAX_TASKS * TCB_SIZE) / 4
        rep stosd
        mov dword [task_count], 0
        mov dword [task_current], 0
        mov dword [sched_tick], 0
        ; No job owns the console yet. -1 rather than 0: PGIDs are task PIDs,
        ; and PID 0 is the scheduler's own - sched_create_task starts handing
        ; out PIDs at 1.
        mov dword [tty_fg_pgid], -1
        mov dword [sched_kbd_tcb], 0
        mov dword [sched_sig_self], 0

        ; Capture the initialised register image once. Every task starts from
        ; it and so does the shell, so a task that never touches the FPU still
        ; has a valid control word the first time it is switched to. The image
        ; must be in the same format the save path writes: a fxsave image
        ; carries MXCSR, and a zeroed one would unmask every SSE exception.
        fninit
        fxsave [fpu_init_image]
.si_fpu_captured:
        push edi
        push esi
        push ecx
        mov esi, fpu_init_image
        mov edi, fpu_shell_area
        mov ecx, FPU_AREA_SIZE / 4
        cld
        rep movsd
        pop ecx
        pop esi
        pop edi
        popad
        ret

;---------------------------------------
; sched_create_task - Register a new task
;  EBX = program entry point (ring 3 EIP)
;  ECX = user-mode stack top (ring 3 ESP)
; Returns:
;  EAX = task ID (0..MAX_TASKS-1), or -1 on failure
;---------------------------------------
sched_create_task:
        pushad
        ; Find a free TCB slot, starting at 1: the slot index is the task's PID,
        ; and PID 0 belongs to the scheduler in every POSIX system - a program
        ; whose getpid() answered 0 could not tell itself from a fork's child.
        ; Slot 0 is never allocated, so it stays FREE and no scan can see it.
        mov edx, 1                 ; slot index
        mov edi, task_table + TCB_SIZE
.find_slot:
        cmp edx, MAX_TASKS
        jge .create_fail
        cmp dword [edi + TCB_STATE], TASK_FREE
        je .found_slot
        ; A detached thread's slot is reclaimed here rather than in the exit
        ; path: its thread is still running on the TCB when it dies, so the
        ; slot is only safe to hand on once nothing is left to run on it.
        cmp dword [edi + TCB_STATE], TASK_ZOMBIE
        jne .find_next
        test dword [edi + TCB_TFLAGS], TFLAG_DETACHED
        jz .find_next
        mov dword [edi + TCB_STATE], TASK_FREE
        mov dword [edi + TCB_PID], 0
        jmp .found_slot
.find_next:
        add edi, TCB_SIZE
        inc edx
        jmp .find_slot

.found_slot:
        ; Every task gets its own area table, taken from the slab cache and
        ; zeroed, so a recycled slot cannot inherit the previous occupant's
        ; mappings - it would let the new task fault in frames it does not own.
        push edx
        push edi
        push ecx                        ; ECX still holds the user stack top
        mov ecx, edx
        call vm_alloc_table
        pop ecx
        pop edi
        pop edx
        test eax, eax
        jz .create_fail

        ; Allocate this task's page directory (a copy of the master directory)
        push edx
        push edi
        call paging_new_pd          ; EAX = PD physical address, or 0
        pop edi
        pop edx
        test eax, eax
        jz .create_fail
        mov [edi + TCB_CR3], eax

        ; Allocate a 4KB page for this task's kernel stack
        push edx
        push edi
        push ebx
        push ecx
        call pmm_alloc_page         ; EAX = physical page address (or 0)
        test eax, eax
        jz .create_fail_pop

        ; Kernel stack top = page + 4096
        mov esi, eax
        add esi, 4096               ; ESI = kstack_top

        pop ecx                     ; user stack
        pop ebx                     ; entry point
        pop edi                     ; TCB pointer
        pop edx                     ; slot index

        ; Store kernel stack page top
        mov [edi + TCB_KSTACK], esi

        ; Build an initial switch frame on the kernel stack
        ; Layout (52 bytes, pushad frame + iretd frame):
        ;   [kstack_top - 4]  = SS3       (USER_DS)
        ;   [kstack_top - 8]  = ESP3      (user stack)
        ;   [kstack_top - 12] = EFLAGS    (0x200 = IF set)
        ;   [kstack_top - 16] = CS3       (USER_CS)
        ;   [kstack_top - 20] = EIP       (entry point)
        ;   [kstack_top - 24] = EAX       (0)
        ;   [kstack_top - 28] = ECX       (0)
        ;   [kstack_top - 32] = EDX       (0)
        ;   [kstack_top - 36] = EBX       (0)
        ;   [kstack_top - 40] = ESP_orig  (ignored by popad)
        ;   [kstack_top - 44] = EBP       (0)
        ;   [kstack_top - 48] = ESI       (0)
        ;   [kstack_top - 52] = EDI       (0)

        ; IRETD frame (top of stack, pushed last by CPU)
        mov dword [esi - 4],  USER_DS       ; SS3
        mov dword [esi - 8],  ecx           ; ESP3
        mov dword [esi - 12], 0x200         ; EFLAGS (IF=1)
        mov dword [esi - 16], USER_CS       ; CS3
        mov dword [esi - 20], ebx           ; EIP = entry point

        ; pushad frame (general-purpose registers, all zero)
        xor eax, eax
        mov dword [esi - 24], eax           ; EAX
        mov dword [esi - 28], eax           ; ECX
        mov dword [esi - 32], eax           ; EDX
        mov dword [esi - 36], eax           ; EBX
        mov dword [esi - 40], eax           ; ESP_orig (ignored)
        mov dword [esi - 44], eax           ; EBP
        mov dword [esi - 48], eax           ; ESI
        mov dword [esi - 52], eax           ; EDI

        ; Saved ESP = kstack_top - 52
        sub esi, 52
        mov [edi + TCB_ESP], esi

        ; Fill remaining TCB fields
        mov [edi + TCB_STATE], dword TASK_READY
        mov [edi + TCB_USTACK], ecx
        mov [edi + TCB_ENTRY], ebx
        mov [edi + TCB_PID], edx
        ; A task created by the shell has no parent. Set this explicitly:
        ; TCB slots are reused and sched_exit_task reads TCB_PPID to decide
        ; whether a zombie can ever be collected, so a stale value from the
        ; previous occupant would mis-route SIGCHLD / strand the slot.
        ; -1 (not 0) is the sentinel: slot 0 is a real PID, and a child of the
        ; task in slot 0 must still be treated as having a parent.
        mov [edi + TCB_PPID], dword -1
        mov [edi + TCB_PRIORITY], dword PRIO_NORMAL
        mov [edi + TCB_SIG_PEND], dword 0
        mov [edi + TCB_SIG_MASK], dword 0
        mov [edi + TCB_PGID], edx        ; Default PGID = own PID
        mov [edi + TCB_EXIT_CODE], dword 0
        ; Break starts after the loaded image (program_brk_init), not at the
        ; top of the window: the heap must grow towards the user stack.
        mov eax, [program_brk_init]
        test eax, eax
        jnz .ct_brk_ready
        mov eax, PROGRAM_BASE + 0x1000
.ct_brk_ready:
        mov [edi + TCB_BRK], eax
        mov [edi + TCB_SIG_HAND], dword 0           ; v11: no handler table yet
        ; v12 POSIX fields
        mov eax, [edi + TCB_UID]
        mov [edi + TCB_EUID], eax          ; EUID = real UID at creation
        mov eax, [edi + TCB_GID]
        mov [edi + TCB_EGID], eax          ; EGID = real GID at creation
        mov [edi + TCB_SID], edx           ; SID = own PID (new session leader)
        mov [edi + TCB_UMASK], dword 0022h ; default umask 022
        mov [edi + TCB_ITIMER_VAL],  dword 0
        mov [edi + TCB_ITIMER_INT],  dword 0
        mov [edi + TCB_SAVED_MASK],  dword 0
        mov [edi + TCB_WAIT_PID],    dword 0
        mov [edi + TCB_ERRNO],       dword 0

        ; The executive's per-process state (M1). A TCB slot is recycled, so
        ; every one of these has to be written: an inherited handle-table
        ; pointer would let a new task operate on the previous occupant's
        ; handles, and an inherited wait set would put it on somebody else's
        ; wait list.
        mov [edi + TCB_HANDLES],   dword 0
        mov [edi + TCB_HCAP],      dword 0
        mov [edi + TCB_HCOUNT],    dword 0
        mov [edi + TCB_TOKEN],     dword 0
        mov [edi + TCB_WAITOBJ],   dword 0
        mov [edi + TCB_WAITRES],   dword 0
        mov [edi + TCB_WAITKIND],  dword 0
        mov [edi + TCB_TFLAGS],    dword 0
        mov [edi + TCB_WAITR],     dword 0
        mov [edi + TCB_PROCOBJ],   dword 0
        mov [edi + TCB_WAITSET],   dword 0
        mov [edi + TCB_SVC],       dword -1
        mov eax, [sess_current]
        mov [edi + TCB_SESS], eax
        ; A new process is its own thread group and starts with no TLS view:
        ; tls_setup_task fills the view once the image has been mapped.
        mov [edi + TCB_TGID], edx
        mov [edi + TCB_TLS_COUNT], dword 0
        mov [edi + TCB_TLS_TOP], dword 0
        ; The object charge is per slot, and a recycled slot must start at zero:
        ; otherwise a new task inherits the previous occupant's count and is
        ; refused creates it never made.
        mov eax, edx
        cmp eax, MAX_TASKS
        jae .ct_no_quota
        mov dword [obj_owner_live + eax*4], 0
.ct_no_quota:

        ; Allocate a private fd table page and inherit the launcher's fd view.
        ; A new task sees the stdin/stdout redirections that were active when it
        ; was created, but later changes are isolated because each task owns its
        ; own page (sched_swap_fd_tables swaps whole pages).
        push edx
        push edi
        call pmm_alloc_page         ; EAX = page address or 0
        pop edi
        pop edx
        test eax, eax
        jz .no_fd_page
        push eax
        push edi
        mov edi, eax
        mov esi, fd_table
        mov ecx, (FD_MAX * FD_ENTRY_SIZE) / 4
        cld
        rep movsd
        mov esi, vfs_fd_table
        mov ecx, FD_PAGE_VFD_BYTES / 4
        rep movsd
        pop edi
        pop eax
        mov [edi + TCB_FD_TABLE_PTR], eax
        ; The copy inherited the creator's descriptors, so it owes a reference
        ; per File object in it.
        call vfs_ref_all
        jmp .fd_page_done
.no_fd_page:
        mov [edi + TCB_FD_TABLE_PTR], dword 0
.fd_page_done:

        ; Start the task from the initialised x87 image (see sched_init).
        push edi
        push esi
        push ecx
        lea edi, [edi + TCB_FPU_AREA]
        mov esi, fpu_init_image
        mov ecx, FPU_AREA_SIZE / 4
        cld
        rep movsd
        pop ecx
        pop esi
        pop edi

        ; Copy task name from task_create_name (set by caller, or default)
        push edi
        push esi
        lea edi, [edi + TCB_NAME]
        mov esi, task_create_name
        mov ecx, 15             ; Max 15 chars + null
.copy_name:
        lodsb
        stosb
        cmp al, 0
        je .name_done
        dec ecx
        jnz .copy_name
        mov byte [edi], 0       ; Force null-terminate
.name_done:
        pop esi
        pop edi

        ; Restore task count increment with correct ECX
        mov ecx, [edi + TCB_USTACK]  ; Restore ECX clobbered by name copy

        inc dword [task_count]

        ; Return task ID in EAX (via pushad slot)
        mov [esp + 28], edx             ; Patch EAX in pushad frame
        popad
        ret

.create_fail_pop:
        ; Kernel-stack allocation failed: release the page directory first.
        ; EDI still holds the TCB pointer (it was pushed, not modified).
        mov eax, [edi + TCB_CR3]
        test eax, eax
        jz  .create_fail_pop_done
        mov dword [edi + TCB_CR3], 0
        call paging_free_pd
.create_fail_pop_done:
        pop ecx
        pop ebx
        pop edi
        pop edx
.create_fail:
        ; The slot never became a task: give its area table back.
        mov ecx, edx
        call vm_free_table
        mov dword [esp + 28], -1        ; Return -1
        popad
        ret

;---------------------------------------
; sched_free_ready_task - release a READY task that never ran
;   In : EAX = task id
;
; Used when a GUI launch cannot isolate the new task's program window. The
; task's page directory is not active (we are in the master directory), so it
; can be freed directly.
;---------------------------------------
sched_free_ready_task:
        pushad
        cmp eax, MAX_TASKS
        jae .sfr_done
        imul eax, TCB_SIZE
        add eax, task_table
        mov edi, eax
        cmp dword [edi + TCB_STATE], TASK_READY
        jne .sfr_done

        ; Release private program-window frames.
        mov eax, [edi + TCB_CR3]
        test eax, eax
        jz .sfr_kstack
        mov ebx, PROGRAM_BASE
        mov ecx, PROGRAM_MAX_SIZE / 4096
        call paging_free_window_private

.sfr_kstack:
        mov eax, [edi + TCB_KSTACK]
        test eax, eax
        jz .sfr_fd
        sub eax, 4096
        call pmm_free_page
        mov dword [edi + TCB_KSTACK], 0
.sfr_fd:
        mov eax, [edi + TCB_FD_TABLE_PTR]
        call vfs_release_all
        mov ecx, [edi + TCB_TGID]
        call vm_free_table
        mov eax, [edi + TCB_TGID]
        call task_args_free
        mov eax, [edi + TCB_FD_TABLE_PTR]
        test eax, eax
        jz .sfr_sig
        call pmm_free_page
        mov dword [edi + TCB_FD_TABLE_PTR], 0
.sfr_sig:
        mov eax, [edi + TCB_SIG_HAND]
        test eax, eax
        jz .sfr_pd
        mov dword [edi + TCB_SIG_HAND], 0
        call pmm_free_page
.sfr_pd:
        mov eax, [edi + TCB_CR3]
        test eax, eax
        jz .sfr_clear
        mov dword [edi + TCB_CR3], 0
        call paging_free_pd
.sfr_clear:
        mov dword [edi + TCB_STATE], TASK_FREE
        mov dword [edi + TCB_PID], 0
        dec dword [task_count]
.sfr_done:
        popad
        ret

;---------------------------------------
; fault_kill_current_task - reap the task that just faulted
;
; Called from the fault handlers after switching to the shared kernel stack.
; Leaves the machine fit to return to either the desktop or the shell: the
; dying task is gone, the shell's fd view is installed and the master page
; directory is active.
;---------------------------------------
fault_kill_current_task:
        pushad
        mov dword [bg_exit_code], 0x80000000
        call sched_get_current_task
        test eax, eax
        jz .fkct_done
        mov edi, eax
        xor ebx, ebx
        call sched_swap_fd_tables
        call sched_swap_fpu
        call sched_exit_task
.fkct_done:
        call sched_restore_shell_fds
        xor eax, eax
        call sched_apply_cr3
        mov dword [tss_struct + 4], KERNEL_STACK
        mov dword [tty_fg_pgid], -1
        mov byte [program_running], 0
        call shell_redir_reset
        call vga_end_program_color
        call vga_reset_color
        popad
        ret

;---------------------------------------
; sched_kill_all_tasks - tear down every task at once
;
; Used when the desktop shuts down: a GUI app must never outlive Burrows,
; because it would keep polling windows and drawing over the restored text
; console. Must run with the master page directory active.
;---------------------------------------
sched_kill_all_tasks:
        pushad
        xor esi, esi                    ; task index
.skat_loop:
        cmp esi, MAX_TASKS
        jge .skat_done
        mov edi, esi
        imul edi, TCB_SIZE
        add edi, task_table
        cmp dword [edi + TCB_STATE], TASK_FREE
        je .skat_next

        ; A thread that is not its group's leader owns only its kernel stack
        ; and its thread-local blocks here. The window, the fd page, the handle
        ; table, the vm areas and the directory belong to the group, and the
        ; leader's turn through this loop releases them once.
        mov eax, [edi + TCB_TGID]
        cmp eax, [edi + TCB_PID]
        je .skat_leader
        call tls_release_thread
        mov eax, [edi + TCB_KSTACK]
        test eax, eax
        jz .skat_thread_clear
        sub eax, 4096
        call pmm_free_page
.skat_thread_clear:
        mov dword [edi + TCB_KSTACK], 0
        mov dword [edi + TCB_USTACK], 0
        mov dword [edi + TCB_STATE], TASK_FREE
        mov dword [edi + TCB_PID], 0
        jmp .skat_next

.skat_leader:
        ; Release the private program-window frames.
        mov eax, [edi + TCB_CR3]
        test eax, eax
        jz .skat_ustack
        mov ebx, PROGRAM_BASE
        mov ecx, PROGRAM_MAX_SIZE / 4096
        call paging_free_window_private

.skat_ustack:
        mov eax, [edi + TCB_USTACK]
        test eax, eax
        jz .skat_kstack
        add eax, 4
        sub eax, BG_STACK_PAGES * 4096
        cmp eax, PROGRAM_BASE
        jb .skat_free_ustack
        mov ebx, PROGRAM_BASE + PROGRAM_MAX_SIZE
        cmp eax, ebx
        jb .skat_kstack                 ; inside the program window
.skat_free_ustack:
        mov ecx, BG_STACK_PAGES
        call cow_release_range

.skat_kstack:
        mov eax, [edi + TCB_KSTACK]
        test eax, eax
        jz .skat_fd
        sub eax, 4096
        call pmm_free_page
        mov dword [edi + TCB_KSTACK], 0
.skat_fd:
        mov eax, [edi + TCB_FD_TABLE_PTR]
        test eax, eax
        jz .skat_sig
        call pmm_free_page
        mov dword [edi + TCB_FD_TABLE_PTR], 0
.skat_sig:
        mov eax, [edi + TCB_SIG_HAND]
        test eax, eax
        jz .skat_vm
        mov dword [edi + TCB_SIG_HAND], 0
        call pmm_free_page
.skat_vm:
        ; Drop the task's mmap areas before its directory disappears; the
        ; frames may still be shared with a fork relative, so release through
        ; the reference counts rather than freeing blindly.
        mov eax, [edi + TCB_CR3]
        test eax, eax
        jz .skat_pd
        mov ecx, [edi + TCB_TGID]
        call vm_release_all
        mov ecx, [edi + TCB_TGID]
        call vm_free_table
        mov eax, [edi + TCB_TGID]
        call task_args_free
.skat_pd:
        ; The master directory is active here, so the task's directory is not
        ; in use and can be released immediately.
        mov eax, [edi + TCB_CR3]
        test eax, eax
        jz .skat_clear
        mov dword [edi + TCB_CR3], 0
        call paging_free_pd
.skat_clear:
        mov dword [edi + TCB_STATE], TASK_FREE
        mov dword [edi + TCB_PID], 0
        mov dword [edi + TCB_USTACK], 0
.skat_next:
        inc esi
        jmp .skat_loop
.skat_done:
        mov dword [task_count], 0
        mov dword [task_current], 0
        popad
        ret

;---------------------------------------
; sched_exit_task - Terminate current task
; Called when a task's program exits.
; Frees the kernel stack page and TCB.
;---------------------------------------
sched_exit_task:
        pushad
        cmp dword [task_count], 0
        je .exit_done

        ; Find the RUNNING task
        mov edi, task_table
        xor edx, edx
.exit_find:
        cmp edx, MAX_TASKS
        jge .exit_done
        cmp dword [edi + TCB_STATE], TASK_RUNNING
        je .exit_found
        add edi, TCB_SIZE
        inc edx
        jmp .exit_find

.exit_found:
        ; A process ends with its last thread, and every thread of it ends
        ; here: the others are stopped first so nothing is left runnable in an
        ; address space that is about to be released.
        call sched_kill_group_mates

        ; A service's task dying is a service failure the SCM has to see, and
        ; it must see it before the slot is recycled.
        cmp dword [edi + TCB_SVC], -1
        je .exit_not_service
        mov eax, [edi + TCB_SVC]
        mov ebx, [bg_exit_code]
        call svc_on_exit
.exit_not_service:

        ; Reap any Prism windows this task owned before the TCB is recycled.
        mov eax, [edi + TCB_TGID]
        call prism_task_exit

        ; Release every handle the task held, and the table itself. A handle
        ; left open at exit is a leak nothing else would ever notice: the
        ; object stays referenced for ever and the table's pages stay charged
        ; to a process that no longer exists.
        call ht_close_all

        ; Free the kernel stack page (kstack_top - 4096 = page base).
        ; Callers switch to KERNEL_STACK before invoking us, so the stack this
        ; runs on is never the page being released here.
        mov eax, [edi + TCB_KSTACK]
        sub eax, 4096
        call pmm_free_page

        ; Release any program-window frames this task copied for itself at exec
        ; time. Frames still shared with the master are left untouched.
        push edi
        mov eax, [edi + TCB_CR3]
        mov ebx, PROGRAM_BASE
        mov ecx, PROGRAM_MAX_SIZE / 4096
        call paging_free_window_private
        pop edi

        ; Release the user stack when it is a separate allocation (background
        ; tasks, and children forked from them). Foreground programs stack at
        ; the top of the program window, covered by the release above. Each page
        ; is released through its reference count, so a stack still shared with
        ; a fork parent/child survives until the last owner exits.
        mov eax, [edi + TCB_USTACK]
        test eax, eax
        jz .exit_no_ustack
        add eax, 4
        sub eax, BG_STACK_PAGES * 4096
        cmp eax, PROGRAM_BASE
        jb  .exit_free_ustack
        mov ebx, PROGRAM_BASE + PROGRAM_MAX_SIZE
        cmp eax, ebx
        jb  .exit_no_ustack            ; inside the program window
.exit_free_ustack:
        mov ecx, BG_STACK_PAGES
        call cow_release_range
.exit_no_ustack:
        ; Released (or never separate) - forget it, so a later kill-all sweep
        ; cannot release the same frames a second time.
        mov dword [edi + TCB_USTACK], 0

        ; Release every mmap area the task still owns: frames are dropped
        ; through their reference counts, so a page shared with a fork parent
        ; survives until the last owner goes away. The records must be gone
        ; before the slot (and its PID) can be reused.
        mov eax, [edi + TCB_CR3]
        test eax, eax
        jz .exit_no_vm
        mov ecx, [edi + TCB_TGID]
        call vm_release_all
.exit_no_vm:

        ; Its area table and argument snapshot have served their purpose: the
        ; records are gone and the slot is about to be reusable.
        mov ecx, [edi + TCB_TGID]
        call vm_free_table
        mov eax, [edi + TCB_TGID]
        call task_args_free

        ; Queue this task's page directory for release. It cannot be freed here:
        ; this runs in the dying task's context, so CR3 may still point at it,
        ; and reusing a directory the CPU is walking corrupts the kernel. The
        ; next CR3 switch releases it (see sched_apply_cr3).
        mov eax, [edi + TCB_CR3]
        test eax, eax
        jz .exit_no_pd
        mov dword [edi + TCB_CR3], 0
        mov [pd_deferred_free], eax
.exit_no_pd:

        ; Free the private fd table page if allocated. The File objects the
        ; descriptors owned have to be dropped first: the page is only the
        ; table, and an object outlives it.
        mov eax, [edi + TCB_FD_TABLE_PTR]
        test eax, eax
        jz .exit_no_fd_page
        call vfs_save_page              ; the page is stale: this task has not
                                        ; switched out, so only the live tables
                                        ; know what it closed
        mov eax, [edi + TCB_FD_TABLE_PTR]
        call vfs_release_all
        mov eax, [edi + TCB_FD_TABLE_PTR]
        call pmm_free_page
        mov [edi + TCB_FD_TABLE_PTR], dword 0
.exit_no_fd_page:
        ; Free the signal handler table page (allocated lazily by sigaction)
        mov eax, [edi + TCB_SIG_HAND]
        test eax, eax
        jz .exit_no_hand
        mov dword [edi + TCB_SIG_HAND], 0
        call pmm_free_page
.exit_no_hand:

        ; Get PID of the dying task for parent wake-up
        mov esi, [edi + TCB_PID]
        mov eax, [bg_exit_code]
        call sched_publish_death
.exit_done:
        popad
        ret

;---------------------------------------
; sched_kill_group_mates - end the other threads of a dying process
;   In : EDI = TCB of the thread whose process is ending
;
; Every other task that names the same thread group belongs to the same
; process, and everything the executive calls "process state" - the directory,
; the fd page, the handle table, the signal table, the vm areas, the argument
; snapshot - is about to be released by the caller. What a thread owns alone is
; a kernel stack and its thread-local blocks, and those go here. A thread that
; has already exited is a zombie that gave both back at exit, so it is only
; marked free.
;
; The caller runs on the shared kernel stack (every exit path switches to it
; first), otherwise this could free the page it is standing on.
;---------------------------------------
sched_kill_group_mates:
        pushad
        mov [.kgm_self], edi
        mov eax, [edi + TCB_TGID]
        mov [.kgm_gid], eax
        mov esi, task_table
        xor edx, edx
.kgm_loop:
        cmp edx, MAX_TASKS
        jge .kgm_done
        mov edi, esi
        cmp dword [edi + TCB_STATE], TASK_FREE
        je .kgm_next
        cmp edi, [.kgm_self]
        je .kgm_next
        mov eax, [edi + TCB_TGID]
        cmp eax, [.kgm_gid]
        jne .kgm_next
        cmp dword [edi + TCB_STATE], TASK_ZOMBIE
        je .kgm_zombie
        call tls_release_thread
        mov eax, [edi + TCB_KSTACK]
        test eax, eax
        jz .kgm_no_kstack
        sub eax, 4096
        call pmm_free_page
        mov dword [edi + TCB_KSTACK], 0
.kgm_no_kstack:
        dec dword [task_count]
.kgm_zombie:
        mov dword [edi + TCB_STATE], TASK_FREE
        mov dword [edi + TCB_PID], 0
        mov dword [edi + TCB_ESP], 0
        mov dword [edi + TCB_TLS_COUNT], 0
.kgm_next:
        add esi, TCB_SIZE
        inc edx
        jmp .kgm_loop
.kgm_done:
        popad
        ret
.kgm_self: dd 0
.kgm_gid:  dd 0

;---------------------------------------
; sched_publish_death - hand a dead task to waitpid and wake its parent
;   In : EDI = TCB of the dying task, ESI = its PID, EAX = exit status
;
; Shared by the normal exit path and by a signal kill, which tears a task down
; without ever running its own exit code; both must leave the same state behind
; or a parent waiting on the task waits forever. The TCB stays in TASK_ZOMBIE so
; waitpid can collect the status. A shell-launched task (PPID = -1) has nobody
; to collect it, so it is reaped at once - otherwise every launch would leak a
; TCB slot.
;---------------------------------------
sched_publish_death:
        pushad
        mov [.spd_tcb], edi
        mov [.spd_pid], esi
        mov [.spd_code], eax
        mov byte [.spd_consumed], 0

        ; Leave PID and exit code for waitpid; stop anything else touching it.
        mov dword [edi + TCB_STATE], TASK_ZOMBIE
        mov dword [edi + TCB_ESP], 0
        mov dword [edi + TCB_KSTACK], 0
        mov [edi + TCB_EXIT_CODE], eax
        mov [bg_exit_code], eax

        dec dword [task_count]

        ; --- Wake anyone blocked in waitpid for this PID ---
        mov edi, task_table
        xor edx, edx
.spd_wake_scan:
        cmp edx, MAX_TASKS
        jge .spd_wake_done
        cmp dword [edi + TCB_STATE], TASK_BLOCKED
        jne .spd_wake_next
        mov ebx, [edi + TCB_WAIT_PID]
        cmp ebx, [.spd_pid]
        je .spd_wake_found
        cmp ebx, -1                     ; waiting for any child?
        jne .spd_wake_next
.spd_wake_found:
        mov dword [edi + TCB_WAIT_PID], 0
        mov dword [edi + TCB_STATE], TASK_READY
        mov ebx, [edi + TCB_ESP]
        mov eax, [.spd_code]
        mov [ebx + 28], eax             ; EAX slot of the waiter's pushad frame
        ; The blocked wait has collected this exit status. Do not hand it
        ; to a second waiter or leave a zombie occupying a task-table slot.
        ; Keep the TCB intact until the SIGCHLD notification below is done.
        mov byte [.spd_consumed], 1
        jmp .spd_wake_done
.spd_wake_next:
        add edi, TCB_SIZE
        inc edx
        jmp .spd_wake_scan
.spd_wake_done:

        ; --- Deliver SIGCHLD to the parent ---
        ; A thread is not a child: its death belongs to its own process, so the
        ; group's parent hears nothing, and the TCB waits for a join even when
        ; the process has no parent to reap it (a foreground program's threads
        ; would otherwise lose their status before waitpid could ask for it).
        mov edi, [.spd_tcb]
        mov eax, [edi + TCB_TGID]
        cmp eax, [edi + TCB_PID]
        jne .spd_done
        mov eax, [edi + TCB_PPID]
        cmp eax, -1
        je .spd_reap                    ; no parent -> nobody will waitpid()
        mov [.spd_parent], eax

        mov edi, task_table
        xor edx, edx
.spd_chld_scan:
        cmp edx, MAX_TASKS
        jge .spd_done
        cmp dword [edi + TCB_STATE], TASK_FREE
        je .spd_chld_next
        mov ebx, [.spd_parent]
        cmp [edi + TCB_PID], ebx
        je .spd_chld_found
.spd_chld_next:
        add edi, TCB_SIZE
        inc edx
        jmp .spd_chld_scan
.spd_chld_found:
        mov ebx, [edi + TCB_SIG_HAND]
        test ebx, ebx
        jz .spd_chld_deliver            ; no handler table: SIG_DFL
        cmp dword [ebx + SIGCHLD * 4], SIG_IGN
        je .spd_done                    ; explicitly ignored
.spd_chld_deliver:
        or dword [edi + TCB_SIG_PEND], (1 << SIGCHLD)
        ; Wake a parent blocked in pause/sigsuspend, but not one in waitpid:
        ; the scan above already handed that one its status.
        cmp dword [edi + TCB_STATE], TASK_BLOCKED
        jne .spd_done
        cmp dword [edi + TCB_WAIT_PID], 0
        jne .spd_done
        mov dword [edi + TCB_STATE], TASK_READY
        jmp .spd_done

.spd_reap:
        mov edi, [.spd_tcb]
        mov dword [edi + TCB_STATE], TASK_FREE
        mov dword [edi + TCB_PID], 0
.spd_done:
        cmp byte [.spd_consumed], 0
        je .spd_return
        mov edi, [.spd_tcb]
        mov dword [edi + TCB_STATE], TASK_FREE
        mov dword [edi + TCB_PID], 0
.spd_return:
        popad
        ret
.spd_tcb:    dd 0
.spd_pid:    dd 0
.spd_code:   dd 0
.spd_parent: dd 0
.spd_consumed: db 0

;---------------------------------------
; sys_waitpid - Wait for a task to exit
; EBX = PID to wait for (-1 = any task)
; Returns: EAX = exit code (0 if unknown/no-exit-code)
;          On error (bad PID / no tasks): EAX = -1
;---------------------------------------
WAITPID_RETRIES equ 2000        ; kept for compatibility (no longer used)

;---------------------------------------
; sys_waitpid - Wait for a task to exit
; EBX = PID to wait for (-1 = any child)
; Returns: EAX = exit code (0 if unknown)
;          On error (bad PID): EAX = -1
;
; If called from a ring-3 task, the caller
; is blocked until the child exits.
; If called from the shell (ring-0), we do
; a single non-blocking scan only.
;---------------------------------------
sys_waitpid:
        pushad
        cmp ebx, 0
        jl .swp_any             ; -1 = wait for any
        je .swp_fail            ; PID 0 is the scheduler, never a user task
        cmp ebx, MAX_TASKS
        jae .swp_fail
        jmp .swp_check_pid
.swp_any:
        cmp ebx, -1
        jne .swp_fail           ; only -1 or >= 0 supported

.swp_check_pid:
        ; First, check if requested task is already a zombie
.swp_scan_zombie:
        mov edi, task_table
        xor ecx, ecx
.swp_scan:
        cmp ecx, MAX_TASKS
        jge .swp_not_found
        cmp dword [edi + TCB_STATE], TASK_FREE
        je .swp_next
        cmp ebx, -1
        je .swp_check_this      ; any PID
        cmp [edi + TCB_PID], ebx
        jne .swp_next
.swp_check_this:
        ; A detached thread is not joinable, alive or dead: nothing was kept for
        ; a joiner, and waiting for it would block on a status nobody is owed.
        test dword [edi + TCB_TFLAGS], TFLAG_DETACHED
        jz .swp_joinable
        cmp ebx, -1
        je .swp_next            ; detached entries don't satisfy wait-any
        jmp .swp_fail
.swp_joinable:
        cmp dword [edi + TCB_STATE], TASK_ZOMBIE
        je .swp_reap
        jmp .swp_next
.swp_next:
        add edi, TCB_SIZE
        inc ecx
        jmp .swp_scan

.swp_reap:
        ; Collect exit code and free TCB slot
        mov eax, [edi + TCB_EXIT_CODE]
        mov dword [edi + TCB_STATE], TASK_FREE
        mov dword [edi + TCB_PID], 0
        mov [esp + 28], eax
        popad
        iretd

.swp_not_found:
        ; No zombie found yet — check if we're a ring-3 task
        ; Inspect CS from the iretd frame: [esp+32..36] after pushad
        ; [esp+36] = CS
        mov eax, [esp + 36]
        and eax, 3
        cmp eax, 3
        jne .swp_fail           ; ring-0 (shell) — give up immediately

        ; We're ring-3: block until child exits
        ; Find our own TCB (TASK_RUNNING)
        push ebx
        call sched_get_current_task
        pop ebx
        test eax, eax
        jz .swp_fail            ; no TCB? shouldn't happen

        mov edi, eax            ; EDI = our TCB

        ; Do not park a task on a PID that cannot publish a death: free,
        ; stale, self and detached targets are errors, not indefinite waits.
        ; Preserve the existing ABI (specific PID, or any joinable task).
        cmp ebx, -1
        je .swp_live_any
        mov ecx, ebx
        imul ecx, TCB_SIZE
        add ecx, task_table
        cmp ecx, edi
        je .swp_fail
        cmp [ecx + TCB_PID], ebx
        jne .swp_fail
        cmp dword [ecx + TCB_STATE], TASK_FREE
        je .swp_fail
        test dword [ecx + TCB_TFLAGS], TFLAG_DETACHED
        jnz .swp_fail
        jmp .swp_block
.swp_live_any:
        mov ecx, task_table + TCB_SIZE
        mov edx, 1
.swp_live_scan:
        cmp edx, MAX_TASKS
        jae .swp_fail
        cmp ecx, edi
        je .swp_live_next
        cmp dword [ecx + TCB_STATE], TASK_FREE
        je .swp_live_next
        test dword [ecx + TCB_TFLAGS], TFLAG_DETACHED
        jnz .swp_live_next
        jmp .swp_block
.swp_live_next:
        add ecx, TCB_SIZE
        inc edx
        jmp .swp_live_scan

.swp_block:
        ; Set TCB_WAIT_PID so sched_exit_task will wake us
        mov [edi + TCB_WAIT_PID], ebx

        ; Save ESP and block. TCB_WAKEUP must be cleared: a task that slept
        ; earlier carries its old deadline here, and sched_wake_sleepers would
        ; wake this wait on the next tick - the parent then resumes with the
        ; EAX it blocked with instead of an exit code. That is the whole reason
        ; waitpid could return 92 (its own syscall number) for a child that
        ; was still running, and why it did so only after a sleep.
        mov [edi + TCB_ESP], esp
        mov dword [edi + TCB_WAKEUP], 0
        mov dword [edi + TCB_STATE], TASK_BLOCKED

        ; Find next READY task to run
        mov ebx, task_table
        xor edx, edx
.swp_find_next:
        cmp edx, MAX_TASKS
        jge .swp_no_next
        cmp dword [ebx + TCB_STATE], TASK_READY
        je .swp_switch_to
        add ebx, TCB_SIZE
        inc edx
        jmp .swp_find_next

.swp_switch_to:
        ; Install the incoming address space and deliver before committing:
        ; the signal frame lives on that task's user stack, and a task that a
        ; default signal action kills here must not be resumed.
        mov eax, ebx
        call sched_apply_cr3
        push edx
        push edi                        ; EDI = our TCB, needed by the fd swap
        mov edi, [ebx + TCB_ESP]
        call sched_deliver_signals
        pop edi
        pop edx
        test eax, eax
        js  .swp_find_next          ; dead — keep scanning from this slot

        ; Swap fd tables: outgoing=EDI, incoming=EBX
        call sched_swap_fd_tables
        call sched_swap_fpu
        mov dword [ebx + TCB_STATE], TASK_RUNNING
        mov [task_current], edx
        mov eax, [ebx + TCB_KSTACK]
        mov [tss_struct + 4], eax
        mov esp, [ebx + TCB_ESP]
        popad
        iretd

.swp_no_next:
        ; No other task to run — the shell idles until the child exits.
        ; (our task remains BLOCKED; timer will wake it when child exits)
        ; EDI=our TCB (outgoing), EBX=0 (incoming=shell)
        ;
        ; This goes to shell_idle, not shell_main: no command finished, so
        ; there is nothing to report and no prompt to print. shell_main also
        ; resumes batch scripts and && / || chains, which would run the next
        ; command of a script because some unrelated child blocked.
        xor ebx, ebx
        call sched_swap_fd_tables
        call sched_swap_fpu
        xor eax, eax
        call sched_apply_cr3          ; back to the master directory
        mov esp, KERNEL_STACK
        jmp shell_idle

.swp_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;---------------------------------------
; sched_set_create_name - name the next task created
;   In : ESI = NUL-terminated program name
; sched_create_task copies task_create_name into the new TCB; without this a
; foreground task would inherit whatever name the last background launch left
; behind (and ps would print the wrong label).
;---------------------------------------
sched_set_create_name:
        pushad
        mov edi, task_create_name
        mov ecx, 16
        cld
        rep movsb
        mov byte [task_create_name + 15], 0
        popad
        ret

;---------------------------------------
; sched_set_task_args - snapshot the launch arguments for a task
;   In : EAX = task id (0..MAX_TASKS-1)
; Copies program_args_buf into the task's private slot. TCB slots are reused,
; so a new launch always overwrites whatever the previous occupant left.
;---------------------------------------
sched_set_task_args:
        pushad
        cmp eax, MAX_TASKS
        jae .ssta_done
        call task_args_slot
        test eax, eax
        jz .ssta_done
        mov edi, eax
        mov esi, program_args_buf
        mov ecx, 512 / 4
        cld
        rep movsd
.ssta_done:
        popad
        ret

;---------------------------------------
; task_args_slot - a task's argument snapshot, allocated on first use
;   In : EAX = task id            Out: EAX = 512-byte buffer, or 0
;
; A slab object per live task instead of a fixed array for MAX_TASKS: most
; tasks never read their arguments, and the array was 64 KB of image for the
; few that do.
;---------------------------------------
task_args_slot:
        pushad
        cmp eax, MAX_TASKS
        jae .tas_fail
        mov [.tas_pid], eax
        mov edx, [task_args_ptr + eax*4]
        test edx, edx
        jnz .tas_have
        mov eax, [cache_task_args]
        call kmem_alloc
        test eax, eax
        jz .tas_fail
        mov edx, [.tas_pid]
        mov [task_args_ptr + edx*4], eax
        mov edx, eax
.tas_have:
        mov [esp + 28], edx
        popad
        ret
.tas_fail:
        mov dword [esp + 28], 0
        popad
        ret
.tas_pid: dd 0

;---------------------------------------
; task_args_free - release a task's argument snapshot
;   In : EAX = task id
;---------------------------------------
task_args_free:
        pushad
        cmp eax, MAX_TASKS
        jae .taf_done
        mov ebx, [task_args_ptr + eax*4]
        test ebx, ebx
        jz .taf_done
        mov dword [task_args_ptr + eax*4], 0
        mov eax, [cache_task_args]
        call kmem_free
.taf_done:
        popad
        ret

;---------------------------------------
; sched_restore_shell_fds - install the shell's saved fd view
;---------------------------------------
sched_restore_shell_fds:
        pushad
        xor ebx, ebx
        call sched_fpu_load
        mov esi, shell_fd_table
        mov edi, fd_table
        mov ecx, (FD_MAX * FD_ENTRY_SIZE) / 4
        cld
        rep movsd
        mov esi, shell_vfd_table
        mov edi, vfs_fd_table
        mov ecx, FD_PAGE_VFD_BYTES / 4
        rep movsd
        popad
        ret

;-----------------------------------------------------------------------
; sched_park_self - give the machine back to the shell while a syscall waits
;
; A blocking syscall spins in ring 0, and the timer only preempts ring-3 code,
; so the shell - which is not a task - could not run again until the program
; exited. A server waiting for a connection therefore froze the console.
;
; Parking saves the waiting task's own kernel context the way the timer saves
; a ring-3 one, marks the task READY and re-enters the shell's idle loop. The
; shell dispatches the task again, iretd returns into the wait, and the syscall
; continues as if nothing happened.
;
; Called from the wait loops of the blocking socket syscalls; returns when the
; task is resumed.
;-----------------------------------------------------------------------
sched_park_self:
        ; Build the frame the scheduler already knows how to restore: the GP
        ; registers, then EIP, CS and EFLAGS. CS is the kernel's own, so the
        ; returning iretd pops three words and lands back in this syscall at
        ; ring 0 - which is exactly the context that has to be preserved.
        pushfd
        push dword 0x08                 ; KERNEL_CS
        push dword .sps_resume
        pushad

        call sched_get_current_task
        test eax, eax
        jz .sps_not_a_task
        mov [sched_park_tcb], eax
        mov [eax + TCB_ESP], esp        ; ESP points at our pushad frame
        mov dword [eax + TCB_STATE], TASK_READY

        ; Hand the live fd and vector views back the way a normal switch does:
        ; the task's copies go into its private page and the shell's come back.
        ; Restoring the shell's alone would discard every descriptor the task
        ; opened since it was last switched in - and the task would then be
        ; handed the *shell's* table when it resumed, so a later close could
        ; land on another task's socket.
        xor ebx, ebx                    ; incoming: the shell
        mov edi, [sched_park_tcb]       ; outgoing: the parked task
        call sched_swap_fd_tables
        call sched_swap_fpu
        xor eax, eax
        call sched_apply_cr3            ; master directory
        mov dword [tss_struct + 4], KERNEL_STACK
        mov esp, KERNEL_STACK
        jmp shell_idle                  ; resumed by the scheduler at .sps_resume
.sps_not_a_task:
        ; The shell has no TCB: drop the frame and carry on.
        popad
        add esp, 12
        ret
.sps_resume:
        ret                             ; back into the wait loop that parked

;---------------------------------------
; sched_start_ready - Run the first READY task, if there is one
;
;   Returns immediately (all registers and EFLAGS preserved) when no task is
;   READY. Otherwise switches to ring 3 and does NOT return: the task's exit
;   path (sys_exit -> sched_force_switch) brings control back to shell_main.
;
;   Why this exists: the PIT handler only preempts ring-3 code, and the shell
;   runs at ring 0. A task created by the shell's `&` operator is therefore
;   never picked up by the timer - nothing is RUNNING to preempt - so without
;   this hook it sits READY forever. The shell calls it while waiting for a
;   fresh command line, which is the one point where it has no context worth
;   preserving.
;
;   The outgoing context is the shell, so its fd view is saved to
;   shell_fd_table before the incoming task's private table is loaded.
;---------------------------------------
sched_start_ready:
        pushad
        pushfd
        cli
        ; Round-robin from the slot after the one that ran last. Restarting the
        ; scan at slot 0 every time starves a later task: a server that parks
        ; on every accept hands the machine back after a few microseconds, so
        ; the task in the lowest slot would be dispatched forever and a second
        ; task would never run at all.
        mov edx, [sched_rr_next]
        cmp edx, MAX_TASKS
        jb .ssr_have_start
        xor edx, edx
.ssr_have_start:
        mov eax, edx
        imul eax, TCB_SIZE
        lea edi, [task_table + eax]
        mov ecx, MAX_TASKS
.ssr_scan:
        cmp dword [edi + TCB_STATE], TASK_READY
        je .ssr_found
        add edi, TCB_SIZE
        inc edx
        cmp edx, MAX_TASKS
        jb .ssr_no_wrap
        xor edx, edx
        mov edi, task_table
.ssr_no_wrap:
        dec ecx
        jnz .ssr_scan

.ssr_none:
        popfd
        popad
        ret

.ssr_found:
        ; Remember where to resume scanning, so the next dispatch starts with
        ; the following task.
        lea eax, [edx + 1]
        cmp eax, MAX_TASKS
        jb .ssr_store_next
        xor eax, eax
.ssr_store_next:
        mov [sched_rr_next], eax
        ; EDI = TCB, EDX = slot; the helper switches to it and never returns.
        jmp sched_switch_to_tcb

;---------------------------------------
; sched_switch_to_tcb - switch from the shell to a READY task
;   In : EDI = TCB pointer, EDX = slot index
;   Out: does not return (iretd into ring 3)
;
; The outgoing context is always the shell, so the global fd view is saved to
; shell_fd_table before the incoming task's private table is loaded.
;---------------------------------------
sched_switch_to_tcb:
        FLAT_DATA_SEGS
        mov dword [edi + TCB_STATE], TASK_RUNNING
        mov [task_current], edx

        push edi
        push edx
        mov ebx, edi            ; incoming TCB
        xor edi, edi            ; outgoing = shell
        call sched_swap_fd_tables
        call sched_swap_fpu
        pop edx
        pop edi

        mov eax, edi
        call sched_apply_cr3
        mov eax, [edi + TCB_KSTACK]
        mov [tss_struct + 4], eax
        mov esp, [edi + TCB_ESP]
        popad
        iretd

;---------------------------------------
; sched_start_task - switch to a specific READY task by id
;   In : EAX = task id (0..MAX_TASKS-1)
;   Out: does not return; falls back to shell_main if the task is not READY
;---------------------------------------
sched_start_task:
        cmp eax, MAX_TASKS
        jae .sst_bad
        mov edx, eax
        imul eax, TCB_SIZE
        add eax, task_table
        mov edi, eax
        cmp dword [edi + TCB_STATE], TASK_READY
        jne .sst_bad
        jmp sched_switch_to_tcb

.sst_bad:
        xor eax, eax
        call sched_apply_cr3
        call sched_restore_shell_fds
        mov dword [tss_struct + 4], KERNEL_STACK
        mov esp, KERNEL_STACK
        jmp shell_main

;---------------------------------------
; sys_yield - SYS_YIELD syscall handler
;---------------------------------------
; sched_try_yield_frame - cooperative yield from a syscall handler
;
; Call with a pushad+iretd frame on the current kernel stack (the normal
; INT 0x80 handler shape). If another task is READY, save the caller's frame,
; mark it READY and switch to that task. Returns immediately when no task is
; ready. Used by GUI_FLIP so a busy GUI app cannot starve its peers.
;
; The caller should write its desired EAX return value into the pushad frame
; before calling; it is restored when the task resumes.
;---------------------------------------
sched_try_yield_frame:
        pushad
        call sched_get_current_task
        test eax, eax
        jz .sty_ret
        mov edi, eax

        ; Round-robin from the slot after the caller so a busy foreground
        ; task cannot starve a later-created GUI app.
        mov edx, [task_current]
        inc edx
        cmp edx, MAX_TASKS
        jb .sty_start_ok
        xor edx, edx
.sty_start_ok:
        mov eax, edx
        imul eax, TCB_SIZE
        lea ebx, [task_table + eax]
        mov ecx, MAX_TASKS
.sty_scan:
        cmp dword [ebx + TCB_STATE], TASK_READY
        je .sty_found
        add ebx, TCB_SIZE
        inc edx
        cmp edx, MAX_TASKS
        jb .sty_no_wrap
        xor edx, edx
        mov ebx, task_table
.sty_no_wrap:
        dec ecx
        jnz .sty_scan
        jmp .sty_ret

.sty_found:
        ; Our pushad is 32 bytes and the call return address another 4, so the
        ; caller's pushad frame starts at esp+36.
        lea eax, [esp + 36]
        mov [edi + TCB_ESP], eax
        mov dword [edi + TCB_STATE], TASK_READY

        ; sched_swap_fd_tables wants EDI=outgoing, EBX=incoming.
        call sched_swap_fd_tables
        call sched_swap_fpu
        mov dword [ebx + TCB_STATE], TASK_RUNNING
        mov [task_current], edx
        mov eax, [ebx + TCB_KSTACK]
        mov [tss_struct + 4], eax
        mov eax, ebx
        call sched_apply_cr3
        mov esp, [ebx + TCB_ESP]
        popad
        iretd

.sty_ret:
        popad
        ret

;---------------------------------------
; sched_force_switch - Switch to another ready task
; Called after a background task has exited (sched_exit_task already
; freed its TCB). Picks the first READY task and IRET to it.
; If no task is ready, falls through to shell_main.
; DOES NOT RETURN (either iretd to ring-3 or jmp shell_main).
;---------------------------------------
sched_force_switch:
        mov edi, task_table
        xor edx, edx
.sfs_scan:
        cmp edx, MAX_TASKS
        jge .sfs_no_task
        cmp dword [edi + TCB_STATE], TASK_READY
        je .sfs_found
        add edi, TCB_SIZE
        inc edx
        jmp .sfs_scan
.sfs_found:
        mov dword [edi + TCB_STATE], TASK_RUNNING
        mov [task_current], edx
        mov eax, edi
        call sched_apply_cr3
        mov eax, [edi + TCB_KSTACK]
        mov [tss_struct + 4], eax
        ; Load incoming task's fd table (EDI=incoming TCB, EBX=0 unused)
        ; Use a direct load: copy the private page into both live tables
        mov eax, [edi + TCB_FD_TABLE_PTR]
        test eax, eax
        jz .sfs_switch
        push esi
        push edi
        push ecx
        mov esi, eax
        mov edi, fd_table
        mov ecx, (FD_MAX * FD_ENTRY_SIZE) / 4
        rep movsd
        mov edi, vfs_fd_table
        mov ecx, FD_PAGE_VFD_BYTES / 4
        rep movsd
        pop ecx
        pop edi
        pop esi
.sfs_switch:
        mov ebx, edi
        call sched_fpu_load
        mov esp, [edi + TCB_ESP]  ; Switch to new task's kernel stack
        popad                      ; Restore its GP registers
        iretd                      ; Resume the ring-3 task
.sfs_no_task:
        ; No other ring-3 task running — hand the machine back to the shell.
        ; A *foreground* program's exit comes through sys_exit's own path,
        ; which goes to shell_main and prints the prompt; this one is reached
        ; only for a background task or a forked child, where no command has
        ; finished and printing another prompt would duplicate the one already
        ; on screen.
        call sched_restore_shell_fds
        xor eax, eax
        call sched_apply_cr3          ; back to the master directory
        mov dword [tss_struct + 4], KERNEL_STACK
        mov esp, KERNEL_STACK
        jmp shell_idle

;
; Cooperatively yields the CPU to the
; next ready task. If no other tasks are
; ready, returns immediately.
;
; Called from the INT 0x80 dispatcher.
; Stack has the IRETD frame from the CPU.
;---------------------------------------
sys_yield:
        ; Fast path: if 0 or 1 tasks, there is nothing to switch to — but a
        ; lone task can still have a signal pending, and nothing else would
        ; deliver it: the timer only advances the quantum when it interrupted
        ; ring 3, and this loop lives in ring 0. So dispatch it here.
        cmp dword [task_count], 2
        jae .yld_switch_path
        call sched_get_current_task
        test eax, eax
        jz .yield_nop               ; shell context: nothing to deliver to
        mov ebx, eax                ; EBX = our own TCB
        pushad
        mov edi, esp                ; EDI = frame base (pushad + iretd)
        mov dword [sched_sig_self], 1
        call sched_deliver_signals
        cmp dword [ebx + TCB_STATE], TASK_RUNNING
        jne sched_self_leave        ; terminated or stopped: leave this stack
        popad
        iretd

.yld_switch_path:
        ; Save all GP registers onto the kernel stack
        pushad

        ; Find the current RUNNING task
        mov edi, task_table
        xor edx, edx
.yld_find_cur:
        cmp edx, MAX_TASKS
        jge .yld_abort              ; No running task? Shouldn't happen
        cmp dword [edi + TCB_STATE], TASK_RUNNING
        je .yld_save
        add edi, TCB_SIZE
        inc edx
        jmp .yld_find_cur

.yld_save:
        ; Save current kernel ESP
        mov [edi + TCB_ESP], esp
        ; Mark as READY
        mov dword [edi + TCB_STATE], TASK_READY

        ; v4.0: Priority-based scheduling with round-robin within same level
        ; Find highest-priority (lowest number) READY task, preferring
        ; tasks after current index for fairness within same priority.
        mov dword [.best_slot], -1
        mov dword [.best_prio], PRIO_IDLE + 1  ; Worse than worst
        mov ecx, MAX_TASKS
        mov esi, edx                ; start from current slot + 1
.yld_prio_scan:
        inc esi
        cmp esi, MAX_TASKS
        jb .yld_prio_check
        xor esi, esi                ; wrap to 0
.yld_prio_check:
        cmp esi, edx               ; back to starting point?
        je .yld_prio_done
        ; Calculate TCB address
        mov eax, esi
        imul eax, TCB_SIZE
        lea ebx, [task_table + eax]
        cmp dword [ebx + TCB_STATE], TASK_READY
        jne .yld_prio_next
        ; Compare priority: lower number = higher priority
        mov eax, [ebx + TCB_PRIORITY]
        cmp eax, [.best_prio]
        jge .yld_prio_next         ; Not better — skip (>= keeps round-robin fairness)
        mov [.best_prio], eax
        mov [.best_slot], esi
.yld_prio_next:
        dec ecx
        jnz .yld_prio_scan

.yld_prio_done:
        ; Check if we found a candidate
        mov esi, [.best_slot]
        cmp esi, -1
        je .yld_no_switch

        ; Calculate TCB for best candidate
        mov eax, esi
        imul eax, TCB_SIZE
        lea ebx, [task_table + eax]
        jmp .yld_switch

.yld_no_switch:
        ; No other ready task found — re-mark self as RUNNING
        mov dword [edi + TCB_STATE], TASK_RUNNING
        ; Deliver pending signals before re-entering ring 3. A program that
        ; yields in a tight loop spends most of its time inside this syscall
        ; (ring 0), where the timer never advances the quantum, so relying on
        ; the timer to deliver would starve it forever.
        mov ebx, edi            ; EBX = our TCB
        mov edi, esp            ; EDI = our kernel frame
        mov dword [sched_sig_self], 1
        call sched_deliver_signals
        cmp dword [ebx + TCB_STATE], TASK_RUNNING
        jne sched_self_leave
        jmp .yld_abort

; Local temporaries (in .data-ish section within code)
.best_slot: dd 0
.best_prio: dd 0
.yld_res:   dd 0

.yld_switch:
        ; EBX = pointer to new task's TCB, ESI = new task index
        ; EDX = caller's slot
        ; Install the incoming address space first: the signal frame is written
        ; onto its user stack, which only exists in its own page directory.
        ; Nothing is committed yet, so a candidate killed by a default action
        ; can be dropped without touching our own fd view or state.
        mov eax, ebx
        call sched_apply_cr3

        ; sched_deliver_signals clobbers EAX/ECX/EDX/ESI — ESI holds the
        ; incoming slot that task_current needs below, so both must survive.
        push edx
        push esi
        mov edi, [ebx + TCB_ESP]
        call sched_deliver_signals
        mov [.yld_res], eax
        pop esi
        pop edx
        cmp dword [.yld_res], 0
        js .yld_resume_self

        ; EDI = outgoing (caller) TCB
        mov eax, edx
        imul eax, TCB_SIZE
        lea edi, [task_table + eax]

        ; Swap fd tables before switching
        call sched_swap_fd_tables
        call sched_swap_fpu
        mov dword [ebx + TCB_STATE], TASK_RUNNING
        mov [task_current], esi

        ; Update TSS ESP0 so future ring-3→0 transitions use the new kernel stack
        mov eax, [ebx + TCB_KSTACK]
        mov [tss_struct + 4], eax

        ; Load the new task's kernel ESP (with its pushad+iretd frame)
        mov esp, [ebx + TCB_ESP]

        ; Restore GP regs and return to the new task's ring-3 context
        popad
        iretd

.yld_resume_self:
        ; The candidate died before we committed to it — resume the caller and
        ; put its address space and TSS back.
        mov eax, edx
        imul eax, TCB_SIZE
        lea edi, [task_table + eax]
        mov dword [edi + TCB_STATE], TASK_RUNNING
        mov eax, edi
        call sched_apply_cr3
        mov eax, [edi + TCB_KSTACK]
        mov [tss_struct + 4], eax
        jmp .yld_abort

.yld_abort:
        ; Couldn't switch — restore current task state and return
        popad
.yield_nop:
        iretd

;---------------------------------------
; sched_self_leave - leave a task whose signal delivery ran on its own stack
;   In : EBX = TCB of the task being left (TASK_FREE or TASK_STOPPED)
;
;   The stack underneath us belongs to that task, so switch to the shared
;   kernel stack before touching anything. A terminated task's kernel stack
;   page was deliberately kept allocated by sched_deliver_signals and is
;   released here; a stopped task keeps its stack, fd view, address space and
;   TCB so fg/bg can resume it.
;
;   Never returns: control goes back to the shell.
;---------------------------------------
sched_self_leave:
        mov esp, KERNEL_STACK
        cmp dword [ebx + TCB_STATE], TASK_FREE
        jne .ssl_keep_kstack
        mov eax, [ebx + TCB_KSTACK]
        test eax, eax
        jz .ssl_keep_kstack
        sub eax, 4096
        call pmm_free_page
        mov dword [ebx + TCB_KSTACK], 0
.ssl_keep_kstack:
        ; Save the outgoing task's fd view (needed if it was only stopped) and
        ; install the shell's.
        mov edi, ebx
        xor ebx, ebx
        call sched_swap_fd_tables
        call sched_swap_fpu
        call sched_restore_shell_fds
        xor eax, eax
        call sched_apply_cr3
        mov dword [tss_struct + 4], KERNEL_STACK
        mov dword [tty_fg_pgid], -1
        mov byte [program_running], 0
        call shell_redir_reset
        call vga_end_program_color
        call vga_reset_color
        sti
        jmp shell_main


;---------------------------------------
; sys_getpid - Return current task PID
; Returns EAX = task PID (or -1 if shell)
;
; The answer is the thread group's id, not the slot: a thread's getpid() has to
; name the process it belongs to, or two threads of one program would disagree
; about which process they are in. Threads are told apart by SYS_CLONE's return
; value and joined by waitpid().
;
; EDI/ECX are the scan registers, so save them: only EAX may carry a value
; back to user space. sys_getpid used to hand back its loop counter in ECX,
; which silently corrupted any caller that kept something there across the
; call (a signal number, for instance).
;---------------------------------------
sys_getpid:
        ; Find RUNNING task
        push ecx
        push edi
        mov edi, task_table
        xor ecx, ecx
.gp_find:
        cmp ecx, MAX_TASKS
        jge .gp_shell
        cmp dword [edi + TCB_STATE], TASK_RUNNING
        je .gp_found
        add edi, TCB_SIZE
        inc ecx
        jmp .gp_find
.gp_found:
        mov eax, [edi + TCB_TGID]
        pop edi
        pop ecx
        iretd
.gp_shell:
        mov eax, -1
        pop edi
        pop ecx
        iretd

;---------------------------------------
; sched_signal_task - deliver a signal to a task, or tear it down now
;   In : EDI = TCB, EAX = signal number (1..NUM_SIGNALS-1)
;   Out: nothing (all registers preserved)
;
; A task that installed a handler gets the signal queued; if it is blocked it
; is made runnable so the next context switch delivers it. Tasks with SIG_DFL
; (or no handler table at all) are destroyed immediately, which keeps kill()
; as decisive as before for programs that never handle signals.
;
; A RUNNING task is always queued: it is the caller itself, and freeing the
; kernel stack we are standing on would corrupt the machine.
;---------------------------------------
sched_signal_task:
        pushad
        mov [.sst_tcb], edi
        mov [.sst_sig], eax

        ; A zombie is dead already and its slot is counted out; a second
        ; teardown would release what is gone and count it twice.
        cmp dword [edi + TCB_STATE], TASK_ZOMBIE
        je  .sst_done

        ; A RUNNING task is the caller itself: always queue, never tear it down
        ; (we are standing on its kernel stack). This also covers SIGKILL.
        cmp dword [edi + TCB_STATE], TASK_RUNNING
        je  .sst_queue

        ; SIGKILL can never be caught, blocked or ignored
        cmp eax, SIGKILL
        je  .sst_kill

        ; SIGCONT resumes a stopped task and is otherwise a no-op
        cmp eax, SIGCONT
        je  .sst_cont

        ; SIGTSTP stops the task unless a handler wants it
        cmp eax, SIGTSTP
        je  .sst_tstp

        ; SIGCHLD's default action is "ignore": never tear a task down for it
        cmp eax, SIGCHLD
        je  .sst_chld

        mov ebx, [edi + TCB_SIG_HAND]
        test ebx, ebx
        jz  .sst_kill
        mov ecx, [ebx + eax * 4]
        cmp ecx, SIG_DFL
        je  .sst_kill
        cmp ecx, SIG_IGN
        je  .sst_done
        jmp .sst_queue             ; a real handler: queue for delivery

.sst_cont:
        cmp dword [edi + TCB_STATE], TASK_STOPPED
        jne .sst_done
        mov dword [edi + TCB_STATE], TASK_READY
        jmp .sst_done

.sst_tstp:
        mov ebx, [edi + TCB_SIG_HAND]
        test ebx, ebx
        jz  .sst_stop
        mov ecx, [ebx + SIGTSTP * 4]
        cmp ecx, SIG_DFL
        jne .sst_queue             ; handler (or SIG_IGN) decides at delivery
.sst_stop:
        ; Ignore a stop request aimed at the caller: it would never resume
        cmp dword [edi + TCB_STATE], TASK_RUNNING
        je  .sst_done
        mov dword [edi + TCB_STATE], TASK_STOPPED
        jmp .sst_done

.sst_chld:
        ; Only a real handler is worth queueing; SIG_DFL/SIG_IGN mean nothing
        ; happens to the task.
        mov ebx, [edi + TCB_SIG_HAND]
        test ebx, ebx
        jz  .sst_done
        mov ecx, [ebx + SIGCHLD * 4]
        cmp ecx, SIG_IGN
        je  .sst_done
        cmp ecx, SIG_DFL
        je  .sst_done
        jmp .sst_queue

.sst_queue:
        mov edi, [.sst_tcb]
        mov eax, [.sst_sig]
        bts dword [edi + TCB_SIG_PEND], eax
        cmp dword [edi + TCB_STATE], TASK_BLOCKED
        jne .sst_done
        mov dword [edi + TCB_STATE], TASK_READY
        jmp .sst_done

.sst_kill:
        mov edi, [.sst_tcb]

        ; A kill ends the process, not one of its threads: the others would
        ; otherwise keep running in an address space this path is about to
        ; release.
        call sched_kill_group_mates
        mov edi, [.sst_tcb]

        ; Destroy the target's windows/surfaces.
        mov eax, [edi + TCB_TGID]

        ; Release the memory the target owned. It never runs its own exit path,
        ; so this is the only chance: program-window frames it copied at exec
        ; time, a separate user stack, and every mmap area with its page-cache
        ; references. Each goes through its reference count, so a frame still
        ; shared with the master or with a fork relative survives.
        mov eax, [edi + TCB_CR3]
        test eax, eax
        jz .sst_kill_no_mem

        mov ebx, PROGRAM_BASE
        mov ecx, PROGRAM_MAX_SIZE / 4096
        call paging_free_window_private

        mov eax, [edi + TCB_USTACK]
        test eax, eax
        jz .sst_kill_no_ustack
        add eax, 4
        sub eax, BG_STACK_PAGES * 4096
        cmp eax, PROGRAM_BASE
        jb  .sst_kill_free_ustack
        mov ebx, PROGRAM_BASE + PROGRAM_MAX_SIZE
        cmp eax, ebx
        jb  .sst_kill_no_ustack        ; inside the program window
.sst_kill_free_ustack:
        mov ecx, BG_STACK_PAGES
        call cow_release_range
.sst_kill_no_ustack:
        mov dword [edi + TCB_USTACK], 0 ; see sched_exit_task: no double release

        mov eax, [edi + TCB_CR3]
        mov ecx, [edi + TCB_TGID]
        call vm_release_all
.sst_kill_no_mem:
        mov ecx, [edi + TCB_TGID]
        call vm_free_table
        mov eax, [edi + TCB_TGID]
        call task_args_free

        ; Free the signal handler table page (allocated lazily by sigaction)
        mov eax, [edi + TCB_SIG_HAND]
        test eax, eax
        jz .sst_no_hand
        mov dword [edi + TCB_SIG_HAND], 0
        call pmm_free_page
.sst_no_hand:

        ; Free the kernel stack page
        mov eax, [edi + TCB_KSTACK]
        test eax, eax
        jz .sst_free_fd
        sub eax, 4096
        call pmm_free_page

.sst_free_fd:
        ; Free private fd table page
        mov eax, [edi + TCB_FD_TABLE_PTR]
        test eax, eax
        jz .sst_free_pd
        call pmm_free_page
        mov dword [edi + TCB_FD_TABLE_PTR], 0

.sst_free_pd:
        ; Queue the page directory (see sched_exit_task: it may be the active one)
        mov eax, [edi + TCB_CR3]
        test eax, eax
        jz .sst_kill_publish
        mov dword [edi + TCB_CR3], 0
        mov [pd_deferred_free], eax

.sst_kill_publish:
        ; A force-torn-down task gives up its Prism windows the same way a
        ; normal exit does.
        mov eax, [edi + TCB_TGID]
        call prism_task_exit
        ; Leave behind exactly what a normal exit leaves: a zombie the parent
        ; can collect, or an immediately reaped slot when nobody can. The high
        ; bit marks an abnormal end, the low byte names the signal that ended
        ; it - a fault reports plain 0x80000000.
        mov esi, [edi + TCB_PID]
        mov eax, [.sst_sig]
        or  eax, 0x80000000
        call sched_publish_death

.sst_done:
        popad
        ret
.sst_tcb: dd 0
.sst_sig: dd 0

;---------------------------------------
; sched_kbd_default_terminate - would this signal's default action kill?
;   In : EDI = TCB, EAX = signal number
;   Out: EAX = 1  SIG_DFL (or no handler table) means "terminate"
;              = 0  a real handler, SIG_IGN, or a non-terminating default
;   Preserves: EBX, ECX, EDI
;---------------------------------------
sched_kbd_default_terminate:
        push ebx
        push ecx
        cmp eax, SIGKILL
        je .kdt_yes
        cmp eax, SIGCONT
        je .kdt_no
        cmp eax, SIGTSTP
        je .kdt_no
        cmp eax, SIGCHLD
        je .kdt_no
        mov ebx, [edi + TCB_SIG_HAND]
        test ebx, ebx
        jz .kdt_yes
        mov ecx, [ebx + eax * 4]
        cmp ecx, SIG_DFL
        je .kdt_yes
.kdt_no:
        xor eax, eax
        jmp .kdt_done
.kdt_yes:
        mov eax, 1
.kdt_done:
        pop ecx
        pop ebx
        ret

;---------------------------------------
; sched_kbd_signal - deliver a keyboard signal to the foreground job
;   In : EAX = signal number
;   Out: EAX = 1  the interrupting context survives (a handler was queued, or
;                 it was not a target at all) — just return to it
;        EAX = 0  the foreground context is gone (killed or stopped) and the
;                 caller must hand the console back to the shell
;
; A SIG_DFL terminate signal aimed at the interrupted task is not queued: it
; stays RUNNING and the caller's abort path tears it down from the shared
; kernel stack. Queueing it would leave the timer to free the very stack the
; task is executing on.
;
; Ctrl+C/Ctrl+Z belong to the terminal, not to "whatever task happens to be
; running": they go to the terminal's foreground process group (tty_fg_pgid),
; so a pipeline is signalled as a unit. When no group is set, the running task
; is the target (a program launched before any group was established).
;
; The TCB that was interrupted is left in sched_kbd_tcb so the caller can save
; its fd view before restoring the shell's.
;---------------------------------------
sched_kbd_signal:
        pushad
        mov [.ksf_sig], eax
        mov dword [.ksf_self_dfl], 0

        ; Remember who we interrupted (may be 0 in the shell/legacy context)
        call sched_get_current_task
        mov [sched_kbd_tcb], eax
        mov [.ksf_cur], eax

        mov ecx, [tty_fg_pgid]
        cmp ecx, -1
        je .ksf_single
        test ecx, ecx
        js  .ksf_single              ; any other negative value: no group

        ; --- Whole foreground process group ---
        mov dword [.ksf_hits], 0
        mov edi, task_table
        xor edx, edx
.ksf_lock:
        cmp edx, MAX_TASKS
        jge .ksf_lock_end
        cmp dword [edi + TCB_STATE], TASK_FREE
        je  .ksf_lock_next
        cmp [edi + TCB_PGID], ecx
        jne .ksf_lock_next
        inc dword [.ksf_hits]
        cmp edi, [.ksf_cur]
        jne .ksf_lock_send
        mov eax, [.ksf_sig]
        call sched_kbd_default_terminate
        test eax, eax
        jz .ksf_lock_send
        mov dword [.ksf_self_dfl], 1
        jmp .ksf_lock_next
.ksf_lock_send:
        mov eax, [.ksf_sig]
        call sched_signal_task
.ksf_lock_next:
        add edi, TCB_SIZE
        inc edx
        jmp .ksf_lock
.ksf_lock_end:
        ; A group that no longer exists (its leader is gone, or the shell never
        ; claimed one) must not swallow the keystroke.
        cmp dword [.ksf_hits], 0
        jne .ksf_verdict
        jmp .ksf_single

.ksf_single:
        ; --- No group: target the running task, if any ---
        mov edi, [.ksf_cur]
        test edi, edi
        jz  .ksf_verdict             ; shell context: nothing to signal
        mov eax, [.ksf_sig]
        call sched_kbd_default_terminate
        test eax, eax
        jz .ksf_single_send
        mov dword [.ksf_self_dfl], 1
        jmp .ksf_verdict
.ksf_single_send:
        mov eax, [.ksf_sig]
        call sched_signal_task

.ksf_verdict:
        cmp dword [.ksf_self_dfl], 0
        jne .ksf_gone                ; default action: caller aborts the task
        ; Can we return to the interrupted context? Only if it still belongs to
        ; a task that is runnable. A task destroyed by a default action is FREE;
        ; a stopped one is TASK_STOPPED. Either way the console goes back to the
        ; shell.
        mov eax, [.ksf_cur]
        test eax, eax
        jz .ksf_no_task
        cmp dword [eax + TCB_STATE], TASK_FREE
        je  .ksf_gone
        cmp dword [eax + TCB_STATE], TASK_STOPPED
        je  .ksf_gone
        mov dword [.ksf_kept], 1
        jmp .ksf_done
.ksf_no_task:
        ; No task (shell or legacy direct-IRET launch): the caller decides. A
        ; legacy program still needs Ctrl+C to abort, and it has no TCB.
        mov dword [.ksf_kept], 0
        jmp .ksf_done
.ksf_gone:
        mov dword [.ksf_kept], 0
.ksf_done:
        mov eax, [.ksf_kept]
        mov [esp + 28], eax          ; EAX of the pushad frame = return value
        popad
        ret
.ksf_sig:      dd 0
.ksf_cur:      dd 0
.ksf_kept:     dd 0
.ksf_hits:     dd 0
.ksf_self_dfl: dd 0

;---------------------------------------
; sys_kill - send a signal to a task or a process group
;   EBX = pid (> 0) or -pgid (< 0)
;   ECX = signal number; anything outside 1..NUM_SIGNALS-1 means SIGTERM
; Returns EAX = 0 if at least one target was signalled, -1 otherwise
;
; Group signalling (-pgid) is what a job-control shell needs to stop a whole
; pipeline. The old ABI only took EBX (pid) and destroyed the task outright;
; callers that leave ECX unset still get SIGTERM and the same visible result.
;
; A signal reaches only a task the sender may touch: itself, another task of
; the same effective user, or anything when the sender is root. Every match is
; checked before anything is delivered, so a group signal is refused whole
; rather than half-delivered.
;---------------------------------------
sys_kill:
        pushad
        mov dword [.sk_sig], SIGTERM
        cmp ecx, 1
        jb  .sk_sig_ready
        cmp ecx, NUM_SIGNALS
        jae .sk_sig_ready
        mov [.sk_sig], ecx
.sk_sig_ready:
        mov dword [.sk_found], 0
        mov dword [.sk_sender_uid], 0     ; kernel context (shell) is root
        mov dword [.sk_sender_pid], 0
        call sched_get_current_task
        test eax, eax
        jz .sk_scan
        mov edx, [eax + TCB_PID]
        mov [.sk_sender_pid], edx
        mov edx, [eax + TCB_EUID]
        mov [.sk_sender_uid], edx

        ; Pass one: find the targets and confirm every one is reachable.
.sk_scan:
        mov edi, task_table
        xor edx, edx
.sk_check:
        cmp edx, MAX_TASKS
        jge .sk_check_done
        cmp dword [edi + TCB_STATE], TASK_FREE
        je  .sk_check_next
        test ebx, ebx
        js  .sk_check_group
        cmp [edi + TCB_PID], ebx
        jne .sk_check_next
        jmp .sk_check_hit
.sk_check_group:
        mov eax, ebx
        neg eax                       ; EBX = -pgid -> EAX = pgid
        cmp [edi + TCB_PGID], eax
        jne .sk_check_next
.sk_check_hit:
        inc dword [.sk_found]
        call sched_may_signal
        jc .sk_fail
.sk_check_next:
        add edi, TCB_SIZE
        inc edx
        jmp .sk_check

.sk_check_done:
        cmp dword [.sk_found], 0
        je .sk_fail

        ; Pass two: deliver. Nothing is signalled unless pass one allowed all.
        mov edi, task_table
        xor edx, edx
.sk_deliver:
        cmp edx, MAX_TASKS
        jge .sk_delivered
        cmp dword [edi + TCB_STATE], TASK_FREE
        je  .sk_deliver_next
        test ebx, ebx
        js  .sk_deliver_group
        cmp [edi + TCB_PID], ebx
        jne .sk_deliver_next
        jmp .sk_deliver_hit
.sk_deliver_group:
        mov eax, ebx
        neg eax
        cmp [edi + TCB_PGID], eax
        jne .sk_deliver_next
.sk_deliver_hit:
        mov eax, [.sk_sig]
        call sched_signal_task
.sk_deliver_next:
        add edi, TCB_SIZE
        inc edx
        jmp .sk_deliver

.sk_delivered:
        mov dword [esp + 28], 0    ; Return EAX=0
        popad
        iretd

.sk_fail:
        mov dword [esp + 28], -1   ; Return EAX=-1
        popad
        iretd

.sk_sig:        dd 0
.sk_found:      dd 0
.sk_sender_uid: dd 0
.sk_sender_pid: dd 0

;---------------------------------------
; sched_may_signal - may the current sender signal this task?
;   In : EDI = target TCB
;   Out: CF clear if allowed, CF set if not. Uses EAX only.
;
; A task may signal itself, another task of the same effective user, or - when
; it is root - anything.
;---------------------------------------
sched_may_signal:
        mov eax, [sys_kill.sk_sender_uid]
        test eax, eax
        jz .sms_ok
        cmp eax, [edi + TCB_EUID]
        je .sms_ok
        mov eax, [sys_kill.sk_sender_pid]
        cmp eax, [edi + TCB_PID]
        je .sms_ok
        stc
        ret
.sms_ok:
        clc
        ret

;---------------------------------------
; sys_proclist - Get task info for a scheduler slot
; EBX = slot index (0..MAX_TASKS-1)
; ECX = pointer to 48-byte output buffer (v4.0 expanded)
; Output buffer:
;   [state(4), pid(4), entry(4), esp(4),
;    priority(4), pgid(4), sig_pending(4), exit_code(4),
;    name(16)]
; Returns: EAX=0 on success, -1 if invalid slot
;---------------------------------------
sys_proclist:
        pushad
        cmp ebx, MAX_TASKS
        jge .spl_fail
        ; Phase 1.2: validate user-supplied output buffer pointer (ECX).
        ; Must lie in identity-mapped user range; otherwise we'd write the
        ; process list to arbitrary kernel memory.
        push eax
        mov eax, ecx
        call validate_user_ptr
        jc .spl_fail_pop
        ; Also check the last byte of the 48-byte output buffer.
        add eax, 47
        call validate_user_ptr
        jc .spl_fail_pop
        pop eax
        ; Calculate TCB address
        mov edi, ebx
        imul edi, TCB_SIZE
        add edi, task_table
        ; Fill output buffer
        mov eax, [edi + TCB_STATE]
        mov [ecx], eax
        mov eax, [edi + TCB_PID]
        mov [ecx + 4], eax
        mov eax, [edi + TCB_ENTRY]
        mov [ecx + 8], eax
        mov eax, [edi + TCB_ESP]
        mov [ecx + 12], eax
        ; v4.0 extended fields
        mov eax, [edi + TCB_PRIORITY]
        mov [ecx + 16], eax
        mov eax, [edi + TCB_PGID]
        mov [ecx + 20], eax
        mov eax, [edi + TCB_SIG_PEND]
        mov [ecx + 24], eax
        mov eax, [edi + TCB_EXIT_CODE]
        mov [ecx + 28], eax
        ; Copy 16-byte name
        push esi
        lea esi, [edi + TCB_NAME]
        lea edi, [ecx + 32]
        mov eax, [esi]
        mov [edi], eax
        mov eax, [esi + 4]
        mov [edi + 4], eax
        mov eax, [esi + 8]
        mov [edi + 8], eax
        mov eax, [esi + 12]
        mov [edi + 12], eax
        pop esi
        mov dword [esp + 28], 0
        popad
        iretd
.spl_fail:
        mov dword [esp + 28], -1
        popad
        iretd
.spl_fail_pop:
        pop eax
        mov dword [esp + 28], -1
        popad
        iretd

;---------------------------------------
; sys_sleep - Block current task for N
;             PIT ticks (each = 10 ms)
;   EBX = number of ticks to sleep
; Returns: EAX = 0 on wakeup
;
; v3.0: Sets TASK_BLOCKED and stores the
;       target wakeup tick in TCB_WAKEUP.
;       irq_timer checks blocked tasks each
;       tick and wakes them when time expires.
;
; When task_count == 0 (shell / single-program context), falls back
; to a HLT-based busy-wait so that timing programs and poll loops
; still work correctly even without a scheduler task.
;---------------------------------------
sys_sleep:
        ; The tick count is kept here, not in EBX: the scan below uses EBX to
        ; walk the task table, so the fallback path used to wait for
        ; "now + a TCB pointer" ticks - effectively forever.
        mov [.sl_ticks], ebx
        cmp dword [task_count], 0
        je .sleep_hlt_fallback

        pushad

        ; Find the current RUNNING task
        mov edi, task_table
        xor edx, edx
.sleep_find:
        cmp edx, MAX_TASKS
        jge .sleep_abort
        cmp dword [edi + TCB_STATE], TASK_RUNNING
        je .sleep_block
        add edi, TCB_SIZE
        inc edx
        jmp .sleep_find

.sleep_block:
        ; Calculate wakeup tick = tick_count + EBX
        mov eax, [tick_count]
        add eax, ebx
        mov [edi + TCB_WAKEUP], eax

        ; Mark as BLOCKED and save ESP
        mov dword [edi + TCB_STATE], TASK_BLOCKED
        mov [edi + TCB_ESP], esp

        ; Try to find another READY task to run
        mov ecx, MAX_TASKS
        mov esi, edx
.sleep_scan:
        inc esi
        cmp esi, MAX_TASKS
        jb .sleep_check
        xor esi, esi
.sleep_check:
        mov eax, esi
        imul eax, TCB_SIZE
        lea ebx, [task_table + eax]
        cmp dword [ebx + TCB_STATE], TASK_READY
        je .sleep_switch
        dec ecx
        jnz .sleep_scan

        ; No other task to run. The question is whether the sleeping task owns
        ; the console:
        ;
        ;   - a program the user is looking at (the terminal's foreground
        ;     group) keeps the CPU and sleeps in the HLT fallback, which is
        ;     what it has always done;
        ;   - everything else - a service, or a background job started with
        ;     `&` - stays blocked and hands the machine back. Nothing preempts
        ;     ring 0, so a background program that hlt-loops through its own
        ;     sleep freezes the console until it exits: `svcrun &` made the
        ;     shell stop answering while it ran.
        cmp dword [edi + TCB_SVC], -1
        jne .sleep_service_home
        mov eax, [tty_fg_pgid]
        cmp eax, -1
        je .sleep_service_home          ; no job owns the console
        cmp [edi + TCB_PGID], eax
        jne .sleep_service_home         ; a background job, not the foreground
        mov dword [edi + TCB_STATE], TASK_RUNNING
        jmp .sleep_abort

.sleep_service_home:
        xor eax, eax
        call sched_apply_cr3
        call sched_restore_shell_fds
        mov dword [tss_struct + 4], KERNEL_STACK
        mov esp, KERNEL_STACK
        ; shell_idle, not shell_main: a service going to sleep is not a command
        ; finishing. Going through shell_main printed a prompt on every sleep,
        ; which for a service that polls twice a second buried the console under
        ; prompts. The shell still repaints when the service prints (see
        ; shell_repaint_if_stale).
        jmp shell_idle

.sleep_switch:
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

.sleep_abort:
        popad
        ; HLT fallback: shell/single-program context, no tasks to switch to
.sleep_hlt_fallback:
        ; Sleep via HLT loop (the timer fires every 10 ms).
        mov eax, [.sl_ticks]
        test eax, eax
        jz .sleep_hlt_done
        push ecx
        mov ecx, [tick_count]
        add ecx, eax            ; wakeup tick = now + ticks
.sleep_hlt_loop:
        hlt
        cmp [tick_count], ecx
        jb .sleep_hlt_loop
        pop ecx
.sleep_hlt_done:
        xor eax, eax
        iretd

.sl_ticks: dd 0

;---------------------------------------
; sched_wake_sleepers - Check all BLOCKED
;     tasks and wake those whose wakeup
;     tick has been reached.
; Called from irq_timer every tick.
; Clobbers: EAX, ECX, EDI (caller saves)
;---------------------------------------
sched_wake_sleepers:
        mov edi, task_table
        xor ecx, ecx
.wake_loop:
        cmp ecx, MAX_TASKS
        jge .wake_done
        cmp dword [edi + TCB_STATE], TASK_BLOCKED
        jne .wake_next
        ; Check if wakeup tick has been reached
        ; TCB_WAKEUP == 0 means indefinite block (pause/sigsuspend) — skip
        cmp dword [edi + TCB_WAKEUP], 0
        je  .wake_next
        mov eax, [tick_count]
        cmp eax, [edi + TCB_WAKEUP]
        jb .wake_next
        ; Wake this task, and forget the deadline: a TCB_WAKEUP left behind
        ; after a completed sleep is a deadline the *next* block inherits,
        ; which is how a waitpid could be woken by a tick that was meant for a
        ; sleep that had already finished.
        mov dword [edi + TCB_WAKEUP], 0
        mov dword [edi + TCB_STATE], TASK_READY
.wake_next:
        add edi, TCB_SIZE
        inc ecx
        jmp .wake_loop
.wake_done:
        ret

;---------------------------------------
; sched_check_alarms — Deliver SIGALRM to tasks whose alarm deadline
;   has been reached.  Called from irq_timer on every PIT tick.
; Clobbers: EAX, ECX, EDI  (caller saves)
;---------------------------------------
sched_check_alarms:
        mov edi, task_table
        xor ecx, ecx
.sca_loop:
        cmp ecx, MAX_TASKS
        jge .sca_done
        cmp dword [edi + TCB_STATE], TASK_FREE
        je  .sca_next
        cmp dword [edi + TCB_ALARM], 0
        je  .sca_next
        mov eax, [tick_count]
        cmp eax, [edi + TCB_ALARM]
        jb  .sca_next
        ; Deadline reached: set SIGALRM pending, disarm alarm
        or  dword [edi + TCB_SIG_PEND], (1 << SIGALRM)
        mov dword [edi + TCB_ALARM], 0
.sca_next:
        add edi, TCB_SIZE
        inc ecx
        jmp .sca_loop
.sca_done:
        ret

;---------------------------------------
; sched_check_itimers — Tick down ITIMER_REAL for all tasks and
;   deliver SIGALRM when the counter reaches zero.
;   Called from irq_timer every PIT tick.
; Clobbers: EAX, ECX, EDI  (caller saves)
;---------------------------------------
sched_check_itimers:
        mov edi, task_table
        xor ecx, ecx
.sci_loop:
        cmp ecx, MAX_TASKS
        jge .sci_done
        cmp dword [edi + TCB_STATE], TASK_FREE
        je  .sci_next
        cmp dword [edi + TCB_ITIMER_VAL], 0
        je  .sci_next
        dec dword [edi + TCB_ITIMER_VAL]
        jnz .sci_next
        ; Counter hit zero — deliver SIGALRM
        or  dword [edi + TCB_SIG_PEND], (1 << SIGALRM)
        ; Wake BLOCKED task so it gets scheduled and the signal delivered
        cmp dword [edi + TCB_STATE], TASK_BLOCKED
        jne .sci_reload
        mov dword [edi + TCB_STATE], TASK_READY
.sci_reload:
        ; Reload interval (0 = one-shot → stays disarmed)
        mov eax, [edi + TCB_ITIMER_INT]
        mov [edi + TCB_ITIMER_VAL], eax
.sci_next:
        add edi, TCB_SIZE
        inc ecx
        jmp .sci_loop
.sci_done:
        ret

; — Dispatch pending user-space signal
;   handlers before iretd to ring-3.
;
;   In : EBX = TCB pointer of the task about to be resumed
;        EDI = base address of the pushad+iretd frame for that task:
;              [edi+0 .. edi+31] = pushad (EDI,ESI,EBP,origESP,EBX,EDX,ECX,EAX)
;              [edi+32] = saved EIP3
;              [edi+36] = saved CS3
;              [edi+40] = saved EFLAGS
;              [edi+44] = saved ESP3
;              [edi+48] = saved SS3
;   Out: EAX = 0  — task is alive, frame may have been redirected to handler
;        EAX = -1 — task was terminated by a default signal action (TCB_STATE
;                   is now TASK_FREE; caller must NOT do popad+iretd)
;   Clobbers: EAX, ECX, EDX, ESI  (preserves EBX, EDI)
;
;   When EBX is the task whose kernel stack this call is running on, set
;   sched_sig_self = 1 first. A default terminate action then leaves the
;   stack page allocated (TCB_KSTACK stays set) and the caller must leave via
;   sched_self_leave, which switches stacks and frees it. The flag is cleared
;   before this function returns.
;=======================================================================
sched_deliver_signals:
.sdel_next:
        ; Compute pending & unmasked signals
        mov eax, [ebx + TCB_SIG_PEND]
        mov ecx, [ebx + TCB_SIG_MASK]
        not ecx
        and eax, ecx                    ; pending & ~masked
        test eax, eax
        jz  .sdel_ok

        bsf ecx, eax                    ; ecx = lowest pending signal number

        ; Clear the pending bit
        mov eax, 1
        shl eax, cl
        not eax
        and [ebx + TCB_SIG_PEND], eax

        ; Get handler table; if none → default action
        mov esi, [ebx + TCB_SIG_HAND]
        test esi, esi
        jz  .sdel_default

        ; Read disposition for this signal
        mov eax, [esi + ecx*4]          ; eax = handler fn, SIG_DFL, or SIG_IGN
        cmp eax, SIG_IGN
        je  .sdel_next                  ; Ignored — consume and check again

        cmp eax, SIG_DFL
        je  .sdel_default               ; Default action

        ; A task parked inside a syscall has a ring-0 frame, which carries no
        ; user stack to build a handler frame on. Put the signal back and let
        ; the next ring-3 resumption deliver it.
        test byte [edi + 36], 3         ; CS in the frame
        jnz .sdel_handler_ok
        mov eax, 1
        shl eax, cl
        or  [ebx + TCB_SIG_PEND], eax
        jmp .sdel_ok
.sdel_handler_ok:

        ; ---- User-space handler ----
        ; eax = handler fn address, ecx = signum, edi = frame base
        ; Build signal frame on user stack:
        ;   new_esp = old_ESP3 - 32
        ;   [new_esp + 0]  = return_address → stub at new_esp+24
        ;   [new_esp + 4]  = signum
        ;   [new_esp + 8]  = saved_eip
        ;   [new_esp + 12] = saved_eflags
        ;   [new_esp + 16] = saved_old_esp3
        ;   [new_esp + 20] = saved_sig_mask (restored by sys_sigreturn)
        ;   [new_esp + 24..31] = sigreturn stub: mov eax,144; int 0x80; nop
        push eax                        ; save handler fn
        push ecx                        ; save signum

        mov edx, [edi + 44]             ; old ESP3
        mov esi, [edi + 32]             ; old EIP3 (to save)
        sub edx, 32                     ; edx = new_esp

        ; Return address = read-only sigreturn trampoline page (no stub on stack)
        mov eax, SIGRETURN_TRAMPOLINE_VADDR
        mov [edx + 0], eax              ; return_address → trampoline

        mov eax, [esp]                  ; signum (from stack)
        mov [edx + 4], eax

        mov [edx + 8],  esi             ; saved_eip
        mov eax, [edi + 40]
        mov [edx + 12], eax             ; saved_eflags
        lea eax, [edx + 32]             ; saved_old_esp3 = new_esp + 32 = old ESP3
        mov [edx + 16], eax

        mov eax, [ebx + TCB_SIG_MASK]
        mov [edx + 20], eax             ; saved_sig_mask

        ; Zero the previously-used stub bytes (no W^X violation)
        mov dword [edx + 24], 0
        mov dword [edx + 28], 0

        pop ecx                         ; discard signum
        pop eax                         ; restore handler fn

        ; Redirect iretd frame to handler
        mov [edi + 32], eax             ; new EIP3 = handler
        and dword [edi + 40], 0xFFFFFEFF ; clear TF in EFLAGS
        mov [edi + 44], edx             ; new ESP3 = signal frame

        jmp .sdel_next                  ; check for more signals

        ; ---- Default signal action ----
.sdel_default:
        cmp ecx, SIGCONT
        je  .sdel_next              ; SIGCONT on running task = no-op
        cmp ecx, SIGTSTP
        je  .sdel_stop
        cmp ecx, SIGCHLD
        je  .sdel_next              ; POSIX: SIGCHLD's default action is ignore.
                                    ; sched_exit_task queues SIGCHLD on every
                                    ; parent, so terminating here killed any
                                    ; parent that yielded after a child died.

        ; All others (SIGKILL, SIGTERM, SIGINT, SIGALRM, etc.): terminate
        ; Destroy the task's windows/surfaces before recycling the TCB.
        mov eax, [ebx + TCB_TGID]
        ; Free the kernel stack page if allocated. A self-delivery runs on that
        ; very page, so it must stay allocated until the caller has switched
        ; away; sched_self_leave releases it there.
        cmp dword [sched_sig_self], 0
        jne .sdel_no_kstack
        mov eax, [ebx + TCB_KSTACK]
        test eax, eax
        jz  .sdel_no_kstack
        sub eax, 4096
        call pmm_free_page
.sdel_no_kstack:
        ; Queue the task's page directory for release at the next CR3 switch
        mov eax, [ebx + TCB_CR3]
        test eax, eax
        jz .sdel_no_pd
        mov dword [ebx + TCB_CR3], 0
        mov [pd_deferred_free], eax
.sdel_no_pd:
        ; Free private fd table page if allocated (always check, independent of kstack)
        mov eax, [ebx + TCB_FD_TABLE_PTR]
        test eax, eax
        jz .sdel_no_fdpage
        call pmm_free_page
        mov dword [ebx + TCB_FD_TABLE_PTR], 0
.sdel_no_fdpage:
        ; Free the signal handler table page
        mov eax, [ebx + TCB_SIG_HAND]
        test eax, eax
        jz .sdel_term_clear
        mov dword [ebx + TCB_SIG_HAND], 0
        call pmm_free_page
.sdel_term_clear:
        mov dword [ebx + TCB_STATE],  TASK_FREE
        mov dword [ebx + TCB_ESP],    0
        ; Keep TCB_KSTACK for a self-delivery: the caller frees the page after
        ; it has moved off this stack (see sched_self_leave).
        cmp dword [sched_sig_self], 0
        jne .sdel_keep_kstack
        mov dword [ebx + TCB_KSTACK], 0
.sdel_keep_kstack:
        dec dword [task_count]
        mov dword [sched_sig_self], 0
        mov eax, -1
        ret                             ; EAX = -1 : task killed

.sdel_stop:
        mov dword [ebx + TCB_STATE], TASK_STOPPED
        ; Fall through to sdel_ok (task stopped, not killed)
.sdel_ok:
        mov dword [sched_sig_self], 0
        xor eax, eax
        ret                             ; EAX = 0 : task alive


;---------------------------------------
; sys_setpriority - Set task priority
;   EBX = PID (or 0 for self)
;   ECX = new priority (PRIO_HIGH..PRIO_IDLE)
; Returns: EAX = 0 on success, -1 on fail
;---------------------------------------
sys_setpriority:
        pushad
        ; Validate priority
        cmp ecx, PRIO_IDLE
        ja .spri_fail
        ; Find task by PID (0 = self = RUNNING task)
        test ebx, ebx
        jnz .spri_by_pid
        ; Find RUNNING task
        mov edi, task_table
        xor edx, edx
.spri_find_run:
        cmp edx, MAX_TASKS
        jge .spri_fail
        cmp dword [edi + TCB_STATE], TASK_RUNNING
        je .spri_set
        add edi, TCB_SIZE
        inc edx
        jmp .spri_find_run
.spri_by_pid:
        mov edi, task_table
        xor edx, edx
.spri_find_pid:
        cmp edx, MAX_TASKS
        jge .spri_fail
        cmp dword [edi + TCB_STATE], TASK_FREE
        je .spri_skip
        cmp [edi + TCB_PID], ebx
        je .spri_set
.spri_skip:
        add edi, TCB_SIZE
        inc edx
        jmp .spri_find_pid
.spri_set:
        mov [edi + TCB_PRIORITY], ecx
        mov dword [esp + 28], 0
        popad
        iretd
.spri_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;---------------------------------------
; sys_getpriority - Get task priority
;   EBX = PID (or 0 for self)
; Returns: EAX = priority level, or -1
;---------------------------------------
sys_getpriority:
        pushad
        test ebx, ebx
        jnz .gpri_by_pid
        ; Find RUNNING task
        mov edi, task_table
        xor edx, edx
.gpri_find_run:
        cmp edx, MAX_TASKS
        jge .gpri_fail
        cmp dword [edi + TCB_STATE], TASK_RUNNING
        je .gpri_get
        add edi, TCB_SIZE
        inc edx
        jmp .gpri_find_run
.gpri_by_pid:
        mov edi, task_table
        xor edx, edx
.gpri_find_pid:
        cmp edx, MAX_TASKS
        jge .gpri_fail
        cmp dword [edi + TCB_STATE], TASK_FREE
        je .gpri_skip
        cmp [edi + TCB_PID], ebx
        je .gpri_get
.gpri_skip:
        add edi, TCB_SIZE
        inc edx
        jmp .gpri_find_pid
.gpri_get:
        mov eax, [edi + TCB_PRIORITY]
        mov [esp + 28], eax
        popad
        iretd
.gpri_fail:
        mov dword [esp + 28], -1
        popad
        iretd

; sys_signal - Send a signal to a task (kill(pid, sig) rules)
;   EBX = target PID, ECX = signal number
; Returns: EAX = 0 on success, -1 on fail
;
; Kept as its own syscall number because the shell's kill/bg/fg builtins use
; it, but the work is done by sys_kill: a single implementation keeps handler
; dispatch, process groups, SIGCONT/SIGTSTP and teardown identical.
;---------------------------------------
sys_signal:
        jmp sys_kill

;---------------------------------------
; sys_setpgid - Set process group ID
;   EBX = PID (0 = self)
;   ECX = new PGID (0 = use own PID)
; Returns: EAX = 0 on success, -1 fail
;---------------------------------------
sys_setpgid:
        pushad
        test ebx, ebx
        jnz .spg_by_pid
        ; Self
        mov edi, task_table
        xor edx, edx
.spg_find_run:
        cmp edx, MAX_TASKS
        jge .spg_fail
        cmp dword [edi + TCB_STATE], TASK_RUNNING
        je .spg_found
        add edi, TCB_SIZE
        inc edx
        jmp .spg_find_run
.spg_by_pid:
        mov edi, task_table
        xor edx, edx
.spg_find:
        cmp edx, MAX_TASKS
        jge .spg_fail
        cmp dword [edi + TCB_STATE], TASK_FREE
        je .spg_skip
        cmp [edi + TCB_PID], ebx
        je .spg_found
.spg_skip:
        add edi, TCB_SIZE
        inc edx
        jmp .spg_find
.spg_found:
        ; ECX=0 means use task's own PID
        test ecx, ecx
        jnz .spg_set
        mov ecx, [edi + TCB_PID]
.spg_set:
        mov [edi + TCB_PGID], ecx
        mov dword [esp + 28], 0
        popad
        iretd
.spg_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;---------------------------------------
; sys_getpgid - Get process group ID
;   EBX = PID (0 = self)
; Returns: EAX = PGID, or -1
;---------------------------------------
sys_getpgid:
        pushad
        test ebx, ebx
        jnz .ggp_by_pid
        mov edi, task_table
        xor edx, edx
.ggp_find_run:
        cmp edx, MAX_TASKS
        jge .ggp_fail
        cmp dword [edi + TCB_STATE], TASK_RUNNING
        je .ggp_get
        add edi, TCB_SIZE
        inc edx
        jmp .ggp_find_run
.ggp_by_pid:
        mov edi, task_table
        xor edx, edx
.ggp_find:
        cmp edx, MAX_TASKS
        jge .ggp_fail
        cmp dword [edi + TCB_STATE], TASK_FREE
        je .ggp_skip
        cmp [edi + TCB_PID], ebx
        je .ggp_get
.ggp_skip:
        add edi, TCB_SIZE
        inc edx
        jmp .ggp_find
.ggp_get:
        mov eax, [edi + TCB_PGID]
        mov [esp + 28], eax
        popad
        iretd
.ggp_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;---------------------------------------
; sys_tcsetpgrp - set the terminal's foreground process group
;   EBX = PGID, or -1 to hand the console back with no owner
; Returns: EAX = 0 on success, -1 if no live task belongs to that group
;
; The terminal (the console) is the object that decides where Ctrl+C and
; Ctrl+Z go. Job control needs exactly this: the shell puts a job's group in
; the foreground, and the keyboard then signals the whole job.
;---------------------------------------
sys_tcsetpgrp:
        pushad
        cmp ebx, -1
        je  .tsp_clear

        ; Only accept a group that exists: otherwise Ctrl+C would be a no-op
        ; forever after a typo.
        mov edi, task_table
        xor edx, edx
.tsp_scan:
        cmp edx, MAX_TASKS
        jge .tsp_fail
        cmp dword [edi + TCB_STATE], TASK_FREE
        je  .tsp_next
        cmp [edi + TCB_PGID], ebx
        je  .tsp_set
.tsp_next:
        add edi, TCB_SIZE
        inc edx
        jmp .tsp_scan

.tsp_set:
        mov [tty_fg_pgid], ebx
        mov dword [esp + 28], 0
        popad
        iretd
.tsp_clear:
        mov dword [tty_fg_pgid], -1
        mov dword [esp + 28], 0
        popad
        iretd
.tsp_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;---------------------------------------
; sys_tcgetpgrp - read the terminal's foreground process group
; Returns: EAX = PGID (-1 when no job owns the console)
;---------------------------------------
sys_tcgetpgrp:
        mov eax, [tty_fg_pgid]
        iretd

;---------------------------------------
; sys_sigmask - Set/get signal mask
;   EBX = 0: get mask, 1: set mask, 2: block signals, 3: unblock signals
;   ECX = new mask (for set/block/unblock)
; Returns: EAX = previous mask, or -1
;---------------------------------------
sys_sigmask:
        pushad
        ; Find RUNNING task
        mov edi, task_table
        xor edx, edx
.smk_find:
        cmp edx, MAX_TASKS
        jge .smk_fail
        cmp dword [edi + TCB_STATE], TASK_RUNNING
        je .smk_found
        add edi, TCB_SIZE
        inc edx
        jmp .smk_find
.smk_found:
        ; Phase 1.4: serialize signal-mask read-modify-write. A timer IRQ
        ; landing between the load of EAX (old mask) and the store could
        ; deliver a signal under the wrong mask.
        cli
        mov eax, [edi + TCB_SIG_MASK]  ; Old mask
        cmp ebx, 0
        je .smk_ret              ; Just get
        cmp ebx, 1
        je .smk_set
        cmp ebx, 2
        je .smk_block
        cmp ebx, 3
        je .smk_unblock
        sti
        jmp .smk_fail
.smk_set:
        mov [edi + TCB_SIG_MASK], ecx
        jmp .smk_ret
.smk_block:
        or [edi + TCB_SIG_MASK], ecx
        jmp .smk_ret
.smk_unblock:
        not ecx
        and [edi + TCB_SIG_MASK], ecx
.smk_ret:
        sti
        mov [esp + 28], eax
        popad
        iretd
.smk_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;---------------------------------------
; sys_taskname - Set name of current task
;   EBX = pointer to name string (max 15 chars)
; Returns: EAX = 0
;---------------------------------------
sys_taskname:
        mov eax, ebx
        call validate_user_ptr
        jc .stn_bad_ptr
        pushad
        ; Find RUNNING task
        mov edi, task_table
        xor edx, edx
.stn_find:
        cmp edx, MAX_TASKS
        jge .stn_done
        cmp dword [edi + TCB_STATE], TASK_RUNNING
        je .stn_set
        add edi, TCB_SIZE
        inc edx
        jmp .stn_find
.stn_set:
        push edi
        lea edi, [edi + TCB_NAME]
        mov esi, ebx
        mov ecx, 15
.stn_copy:
        lodsb
        stosb
        cmp al, 0
        je .stn_pad
        dec ecx
        jnz .stn_copy
        mov byte [edi], 0
.stn_pad:
        pop edi
.stn_done:
        mov dword [esp + 28], 0
        popad
        iretd
.stn_bad_ptr:
        mov eax, 0
        iretd

;---------------------------------------
; sched_apply_cr3 - install an address space
;   In : EAX = TCB pointer, or 0 for the kernel/shell (master directory)
; Clobbers EAX and EFLAGS only.
;
; Always installs a valid directory: after a task has exited its directory is no
; longer safe to run on, so "no task" means the master. This also releases any
; page directory queued in pd_deferred_free by a teardown path - that can only
; be done once CR3 no longer points at it, which is exactly here.
;---------------------------------------
sched_apply_cr3:
        push edx
        mov  edx, eax                   ; the incoming task, for its TLS view
        test eax, eax
        jz   .sac_master
        mov  eax, [eax + TCB_CR3]
        test eax, eax
        jz   .sac_master
        mov  cr3, eax
        jmp  .sac_release
.sac_master:
        mov  eax, PAGE_DIR_ADDR
        mov  cr3, eax
.sac_release:
        mov  eax, [pd_deferred_free]
        test eax, eax
        jz   .sac_view
        mov  dword [pd_deferred_free], 0
        call paging_free_pd
.sac_view:
        ; A thread-local base slot lives in the image, which the whole thread
        ; group shares, so it only means anything for the thread running now.
        ; Every path into a task comes through here, so this is where the
        ; incoming thread's view is installed.
        test edx, edx
        jz   .sac_done
        call tls_apply_view
.sac_done:
        pop  edx
        ret

;---------------------------------------
; sched_get_current_task - Find the TCB of the currently running task
; Returns: EAX = pointer to TCB, or 0 if no task is running
;
; task_current names the task the scheduler last switched to, so it is asked
; first: scanning for the first TASK_RUNNING slot finds whichever task happens
; to sit lowest in the table, and a slot that was switched away from without
; being marked READY stays RUNNING. getpid used to answer with that task's PID,
; so a program launched while another task was running in a lower slot was told
; it was that task. The state is still checked before the slot is believed,
; because task_current also holds the last task switched away from while the
; shell runs in ring 0.
;---------------------------------------
sched_get_current_task:
        push edi
        push edx
        mov edx, [task_current]
        cmp edx, MAX_TASKS
        jae .scan
        mov eax, edx
        imul eax, TCB_SIZE
        add eax, task_table
        cmp dword [eax + TCB_STATE], TASK_RUNNING
        je .have
.scan:
        mov edi, task_table
        xor edx, edx
.find_running:
        cmp edx, MAX_TASKS
        jge .not_found
        cmp dword [edi + TCB_STATE], TASK_RUNNING
        je .found
        add edi, TCB_SIZE
        inc edx
        jmp .find_running
.found:
        mov eax, edi
.have:
        pop edx
        pop edi
        ret
.not_found:
        xor eax, eax
        pop edx
        pop edi
        ret

;---------------------------------------
; sys_getppid - return parent PID of calling task
; Returns: EAX = parent PID (0 = shell/init)
;---------------------------------------
sys_getppid:
        ; Find RUNNING task and read TCB_PPID. Same register contract as
        ; sys_getpid: EDI/ECX are scratch, so preserve them for the caller.
        push ecx
        push edi
        mov edi, task_table
        xor ecx, ecx
.gpp_find:
        cmp ecx, MAX_TASKS
        jge .gpp_shell
        cmp dword [edi + TCB_STATE], TASK_RUNNING
        je .gpp_found
        add edi, TCB_SIZE
        inc ecx
        jmp .gpp_find
.gpp_found:
        mov eax, [edi + TCB_PPID]
        cmp eax, -1             ; no parent → report 0 (shell/init)
        jne .gpp_ret
        xor eax, eax
.gpp_ret:
        pop edi
        pop ecx
        iretd
.gpp_shell:
        xor eax, eax
        pop edi
        pop ecx
        iretd

;=======================================================================
; sys_fork — SYS_FORK (103) — Create child process (v9.0)
;
; Returns: EAX = child PID to parent, 0 to child, -1 on error.
;
; The child starts at the same user EIP as the parent (the instruction
; after "int 0x80") with EAX=0.  Both receive their own kernel and user
; stacks (BG_STACK_PAGES pages copied from parent).  Address space is
; shared (vfork-style) until per-process page tables land in v9.x.
;=======================================================================
sys_fork:
        pushad

        ;--- 1. Find the running task (parent) ---
        ; sched_get_current_task, not a scan for the first TASK_RUNNING slot:
        ; the scan can land on a task that was switched away from, and then the
        ; child's TCB_PPID names a stranger.
        call sched_get_current_task
        test eax, eax
        jz   .fork_fail         ; Not inside a task (shell context)
        mov  edi, eax

.fork_have_parent:
        ; EDI = parent TCB; save key fields
        mov  eax, [edi + TCB_PID]
        mov  [fork_parent_pid], eax
        mov  [fork_parent_tcb], edi

        ;--- 2. Find a free TCB slot for the child ---
        ; From 1, as sched_create_task does: the slot index is the child's PID,
        ; and a child in slot 0 would get PID 0 - the value fork returns to say
        ; "you are the child". The parent then could not tell itself from it.
        mov  esi, task_table + TCB_SIZE
        mov  edx, 1
.fork_find_slot:
        cmp  edx, MAX_TASKS
        jge  .fork_fail
        cmp  dword [esi + TCB_STATE], TASK_FREE
        je   .fork_have_slot
        add  esi, TCB_SIZE
        inc  edx
        jmp  .fork_find_slot

.fork_have_slot:
        ; ESI = child TCB, EDX = child slot index (= child PID)
        mov  [fork_child_tcb], esi
        mov  [fork_child_pid_slot], edx

        ;--- 3. Allocate child kernel stack (4 KB page) ---
        call pmm_alloc_page
        test eax, eax
        jz   .fork_fail
        add  eax, 4096              ; kstack_top
        mov  [fork_child_kstop], eax

        ;--- 4. Child user stack: shared with the parent, copy-on-write ---
        ; fork() no longer allocates and copies 64 KB: cow_fork_share marks the
        ; parent's frames read-only and lets the first write in either process
        ; take a private copy. The child's ESP3 and TCB_USTACK are the parent's
        ; (the TCB copy and frame copy below already inherit them).

        ;--- 6. Build child kernel-stack frame ---
        ; Current parent kernel stack (ESP after our pushad) layout:
        ;   [esp+ 0..31] = pushad frame (EDI ESI EBP _ EBX EDX ECX EAX)
        ;   [esp+32..51] = CPU IRETD frame (EIP CS EFLAGS ESP3 SS3)
        ; Copy 52 bytes → child kernel stack, then patch EAX=0 and ESP3.
        mov  edi, [fork_child_kstop]
        sub  edi, 52                ; child kernel ESP
        mov  [fork_child_kesp], edi
        mov  esi, esp               ; parent kernel ESP (pushad is top of frame)
        mov  ecx, 52 / 4
        rep  movsd

        ; Patch EAX slot in child pushad frame = 0 (child return value)
        ; pushad frame: [esp+0]=EDI [+4]=ESI [+8]=EBP [+12]=ESP_orig
        ;               [+16]=EBX  [+20]=EDX [+24]=ECX [+28]=EAX
        ; ESP3 needs no patch any more: the child runs on the parent's stack
        ; (shared copy-on-write), so the copied frame is already correct.
        mov  edi, [fork_child_kesp]
        mov  dword [edi + 28], 0    ; child EAX = 0

        ;--- 7. Populate child TCB ---
        ; Copy parent TCB as base (inherits open files, env, signals, brk, etc.)
        mov  esi, [fork_parent_tcb]
        mov  edi, [fork_child_tcb]
        mov  ecx, TCB_SIZE / 4
        rep  movsd

        ; Overwrite child-specific fields
        mov  edi, [fork_child_tcb]
        mov  eax, [fork_child_pid_slot]
        mov  [edi + TCB_PID],    eax        ; child PID = slot index
        mov  [edi + TCB_TGID],   eax        ; and it leads its own thread group
        mov  eax, [fork_parent_pid]
        mov  [edi + TCB_PPID],   eax        ; parent PID
        mov  dword [edi + TCB_STATE], TASK_READY
        mov  eax, [fork_child_kstop]
        mov  [edi + TCB_KSTACK], eax
        mov  eax, [fork_child_kesp]
        mov  [edi + TCB_ESP],    eax
        ; TCB_USTACK is deliberately not touched: the TCB copy above already
        ; carries the parent's stack top, which the copy-on-write share below
        ; makes correct for the child.
        mov  dword [edi + TCB_SIG_PEND],  0  ; clear pending signals for child
        ; Same reason as sched_create_task: the child's slot may be recycled, and
        ; the objects the fork inherits stay charged to whoever created them.
        mov  eax, [fork_child_pid_slot]
        cmp  eax, MAX_TASKS
        jae  .fork_no_quota
        mov  dword [obj_owner_live + eax*4], 0
.fork_no_quota:
        mov  dword [edi + TCB_ALARM],     0  ; no alarm inherited by child
        mov  dword [edi + TCB_SIG_HAND],  0  ; v11: child starts with no signal handlers
        ; v12: reset child's itimers and sigsuspend saved mask
        mov  dword [edi + TCB_ITIMER_VAL],  0
        mov  dword [edi + TCB_ITIMER_INT],  0
        mov  dword [edi + TCB_SAVED_MASK],  0
        ; Reset child's wait/errno/fd table fields (must NOT inherit parent's)
        mov  dword [edi + TCB_WAIT_PID],    0
        mov  dword [edi + TCB_ERRNO],       0

        ; The executive's per-process state is the child's alone. Copying the
        ; parent's handle table pointer would give two tasks one table - one
        ; close would free a handle the other is still holding, and the
        ; parent's wait set would put the child on somebody else's wait list.
        mov  dword [edi + TCB_HANDLES],     0
        mov  dword [edi + TCB_HCAP],        0
        mov  dword [edi + TCB_HCOUNT],      0
        mov  dword [edi + TCB_TOKEN],       0
        mov  dword [edi + TCB_WAITOBJ],     0
        mov  dword [edi + TCB_WAITRES],     0
        mov  dword [edi + TCB_WAITKIND],    0
        mov  dword [edi + TCB_WAITR],       0
        mov  dword [edi + TCB_PROCOBJ],     0
        mov  dword [edi + TCB_WAITSET],     0

        ;--- Inherit the parent's argument snapshot ---
        ; The child is the same program until it execs, so it must report the
        ; same arguments. Both slots come from the slab cache, so this is a
        ; copy, not an inherited pointer.
        mov  eax, [fork_parent_pid]
        call task_args_slot
        test eax, eax
        jz   .fork_args_done
        mov  [fork_parent_args], eax
        mov  eax, [fork_child_pid_slot]
        call task_args_slot
        test eax, eax
        jz   .fork_args_done
        push edi                        ; EDI holds the child TCB
        mov  edi, eax
        mov  esi, [fork_parent_args]
        mov  ecx, 512 / 4
        cld
        rep  movsd
        pop  edi
.fork_args_done:

        ;--- Inherit the parent's mmap areas ---
        ; The child's directory is cloned from the parent's, so it maps the
        ; same virtual ranges and needs the same records; cow_fork_share then
        ; makes the frames copy-on-write. The child's table comes from the
        ; slab cache, so the records have to be copied into it first.
        mov  ecx, [fork_child_pid_slot]
        call vm_alloc_table
        test eax, eax
        jz   .fork_fail_pd

        push edi                        ; child TCB
        mov  ecx, [fork_parent_pid]
        call vm_area_base
        mov  esi, eax
        mov  ecx, [fork_child_pid_slot]
        call vm_area_base
        mov  edi, eax
        mov  ecx, (VM_AREAS_PER_TASK * VM_AREA_SIZE) / 4
        cld
        rep  movsd
        mov  ecx, [fork_parent_pid]
        mov  eax, [vm_next + ecx*4]
        mov  ecx, [fork_child_pid_slot]
        mov  [vm_next + ecx*4], eax
        pop  edi                        ; child TCB

        ;--- 8a. Child gets its own page directory ---
        ; The TCB copy above inherited the parent's TCB_CR3, but the directory
        ; itself must be cloned from the PARENT (not the master): if the parent
        ; already exec'd, its private program tables are the child's image.
        push edi
        mov eax, [edi + TCB_CR3]
        call paging_clone_pd
        pop edi
        test eax, eax
        jz   .fork_fail_pd
        mov  [edi + TCB_CR3], eax

        ;--- 8a-bis. Share the parent's user frames copy-on-write ---
        ; Both directories keep pointing at the same frames, marked read-only;
        ; the first write in either process copies its own private frame.
        push edi
        mov  eax, [edi + TCB_CR3]
        call cow_fork_share             ; EAX = 0 ok, -1 OOM
        pop  edi
        test eax, eax
        js   .fork_fail_cow

        ;--- 8b. Allocate child's private fd table page (copy parent's) ---
        push edi                        ; save child TCB
        call pmm_alloc_page             ; EAX = new page or 0
        pop  edi
        test eax, eax
        jnz  .fork_have_fd_page
        ; OOM: could not allocate fd page — child gets no open fds
        mov  dword [edi + TCB_FD_TABLE_PTR], 0
        jmp  .fork_fd_done
.fork_have_fd_page:
        ; Copy the parent's live fd view (legacy + VFD) into the child's page
        push eax                        ; save child fd page addr
        push edi
        mov  edi, eax
        mov  esi, fd_table
        mov  ecx, (FD_MAX * FD_ENTRY_SIZE) / 4
        cld
        rep  movsd
        mov  esi, vfs_fd_table
        mov  ecx, FD_PAGE_VFD_BYTES / 4
        rep  movsd
        pop  edi
        pop  eax
        mov  [edi + TCB_FD_TABLE_PTR], eax
        ; The copy inherits the descriptors, not the objects' references: give
        ; the child's table a reference per entry so a close on either side
        ; drops exactly one.
        call vfs_ref_all
.fork_fd_done:

        inc  dword [task_count]

        ;--- 8. Return child PID to parent ---
        mov  eax, [fork_child_pid_slot]
        mov  [esp + 28], eax        ; patch EAX in parent pushad frame

        popad
        iretd

.fork_fail_pd:
        ; Could not allocate the child's page directory (or its area table). The
        ; TCB currently holds the PARENT's PD (inherited by the copy): zero it so
        ; nothing frees the parent's directory, free the slot, and release the
        ; kernel stack. vm_free_table tolerates a table that was never created.
        mov  ecx, [fork_child_pid_slot]
        call vm_free_table
        mov  edi, [fork_child_tcb]
        mov  dword [edi + TCB_CR3], 0
        mov  dword [edi + TCB_STATE], TASK_FREE
        mov  eax, [fork_child_kstop]
        sub  eax, 4096
        call pmm_free_page
        mov  dword [esp + 28], -1
        popad
        iretd

.fork_fail_cow:
        ; cow_fork_share could not privatise a page table (OOM). No PTE was
        ; touched, so the child directory can simply be released.
        mov  ecx, [fork_child_pid_slot]
        call vm_free_table
        mov  edi, [fork_child_tcb]
        mov  eax, [edi + TCB_CR3]
        call paging_free_pd
        mov  dword [edi + TCB_CR3], 0
        mov  dword [edi + TCB_STATE], TASK_FREE
        mov  eax, [fork_child_kstop]
        sub  eax, 4096
        call pmm_free_page
        mov  dword [esp + 28], -1
        popad
        iretd

.fork_fail_kstack:
        ; Release kernel stack page before failing
        mov  eax, [fork_child_kstop]
        sub  eax, 4096
        call pmm_free_page
.fork_fail:
        mov  dword [esp + 28], -1
        popad
        iretd

;=======================================================================
; sys_clone — SYS_CLONE (204) — a second thread in the calling process
;
;   In : EBX = entry point (ring 3 EIP)
;        ECX = initial user ESP, a stack the caller prepared
;        EDX = flags (must be 0: every thread this tree makes shares memory)
;   Out: EAX = the new thread's id to the caller, 0 in the new thread
;
; A thread is a task that shares its process: the same address space, the same
; descriptor page, the same handle table, token, signal table, break and vm
; areas. What is its own is a kernel stack, a user stack and its thread-local
; blocks. That is why this is a copy of the caller's TCB rather than of the
; process's: everything shared is already the same pointer, and every field
; overwritten below is one that must not be shared.
;
; The entry point and the stack are the caller's choices, so the kernel needs to
; know nothing about a calling convention: a C caller pushes an argument and a
; return address on the new stack and names its function, which makes the new
; thread's first instruction a normal function call. The return address is the
; thread's own exit, so returning from the function ends the thread.
;=======================================================================
sys_clone:
        pushad
        mov dword [.cl_kstop], 0
        mov [.cl_entry], ebx
        mov [.cl_stack], ecx
        test edx, edx
        jnz .cl_fail                    ; no flag is defined yet

        call sched_get_current_task
        test eax, eax
        jz .cl_fail                     ; the shell is not a thread
        mov edi, eax
        mov [.cl_parent], edi

        mov eax, [.cl_entry]
        call validate_user_ptr
        jc .cl_fail
        mov eax, [.cl_stack]
        call validate_user_ptr
        jc .cl_fail

        ; From 1, like every other task: slot 0 is the scheduler's, and a thread
        ; in it would be handed id 0 - the value clone returns to say "you are
        ; the child".
        mov esi, task_table + TCB_SIZE
        mov edx, 1
.cl_find_slot:
        cmp edx, MAX_TASKS
        jge .cl_fail
        cmp dword [esi + TCB_STATE], TASK_FREE
        je .cl_have_slot
        ; The detached thread has already left its kernel stack. Just as
        ; sched_create_task does, recycle its unjoinable zombie on allocation.
        cmp dword [esi + TCB_STATE], TASK_ZOMBIE
        jne .cl_next_slot
        test dword [esi + TCB_TFLAGS], TFLAG_DETACHED
        jnz .cl_have_slot
.cl_next_slot:
        add esi, TCB_SIZE
        inc edx
        jmp .cl_find_slot
.cl_have_slot:
        mov [.cl_child_tcb], esi
        mov [.cl_child_pid], edx

        ; Kernel stack, then the switch frame: a thread that has never run and
        ; one that was preempted look the same to the scheduler.
        call pmm_alloc_page
        test eax, eax
        jz .cl_fail
        add eax, 4096
        mov [.cl_kstop], eax
        mov esi, eax
        mov dword [esi - 4],  USER_DS
        mov ecx, [.cl_stack]
        mov dword [esi - 8],  ecx       ; ESP3
        mov dword [esi - 12], 0x200     ; EFLAGS (IF=1)
        mov dword [esi - 16], USER_CS
        mov ecx, [.cl_entry]
        mov dword [esi - 20], ecx       ; EIP
        xor eax, eax                    ; every general register zero, EAX=0
        mov ecx, 8
        lea edi, [esi - 52]
        cld
        rep stosd
        sub esi, 52
        mov [.cl_kesp], esi

        ; The TCB starts as a copy of the caller's: a thread inherits its
        ; process. Then every field that must not be shared is written.
        mov esi, [.cl_parent]
        mov edi, [.cl_child_tcb]
        mov ecx, TCB_SIZE / 4
        rep movsd

        mov edi, [.cl_child_tcb]
        mov eax, [.cl_child_pid]
        mov [edi + TCB_PID], eax        ; the thread id
        mov eax, [.cl_parent]
        mov eax, [eax + TCB_TGID]
        mov [edi + TCB_TGID], eax       ; the process it belongs to
        mov dword [edi + TCB_TFLAGS], 0 ; a new thread is joinable and uncancelled
        mov dword [edi + TCB_STATE], TASK_READY
        mov eax, [.cl_kstop]
        mov [edi + TCB_KSTACK], eax
        mov eax, [.cl_kesp]
        mov [edi + TCB_ESP], eax
        mov eax, [.cl_stack]
        mov [edi + TCB_USTACK], eax
        mov eax, [.cl_entry]
        mov [edi + TCB_ENTRY], eax
        ; State that belongs to a running thread, not to the process.
        mov dword [edi + TCB_EXIT_CODE],   0
        mov dword [edi + TCB_SIG_PEND],    0
        mov dword [edi + TCB_ITIMER_VAL],  0
        mov dword [edi + TCB_ITIMER_INT],  0
        mov dword [edi + TCB_SAVED_MASK],  0
        mov dword [edi + TCB_ALARM],       0
        mov dword [edi + TCB_WAKEUP],      0
        mov dword [edi + TCB_WAIT_PID],    0
        mov dword [edi + TCB_WAITOBJ],     0
        mov dword [edi + TCB_WAITRES],     0
        mov dword [edi + TCB_WAITKIND],    0
        mov dword [edi + TCB_WAITR],       0
        mov dword [edi + TCB_ERRNO],       0
        mov dword [edi + TCB_SVC],        -1   ; a thread does not run a service
        mov dword [edi + TCB_TLS_COUNT],   0   ; tls_thread_setup fills it
        ; Its slot may be recycled: the objects it inherits stay charged to
        ; whoever created them, exactly as for a task the shell starts.
        mov eax, [.cl_child_pid]
        cmp eax, MAX_TASKS
        jae .cl_no_quota
        mov dword [obj_owner_live + eax*4], 0
.cl_no_quota:

        ; Start from the initialised x87 image, not the caller's registers.
        push edi
        lea edi, [edi + TCB_FPU_AREA]
        mov esi, fpu_init_image
        mov ecx, FPU_AREA_SIZE / 4
        cld
        rep movsd
        pop edi

        lea edi, [edi + TCB_NAME]
        mov esi, .cl_name
        mov ecx, 15
.cl_name_copy:
        lodsb
        stosb
        test al, al
        jz .cl_name_done
        dec ecx
        jnz .cl_name_copy
        mov byte [edi], 0
.cl_name_done:

        mov edi, [.cl_child_pid]
        call tls_thread_setup

        inc dword [task_count]
        mov eax, [.cl_child_pid]
        mov [esp + 28], eax
        popad
        iretd

.cl_fail:
        mov eax, [.cl_kstop]
        test eax, eax
        jz .cl_fail_done
        sub eax, 4096
        call pmm_free_page
.cl_fail_done:
        mov dword [esp + 28], -1
        popad
        iretd

.cl_name:      db "thread", 0
.cl_entry:     dd 0
.cl_stack:     dd 0
.cl_parent:    dd 0
.cl_child_tcb: dd 0
.cl_child_pid: dd 0
.cl_kstop:     dd 0
.cl_kesp:      dd 0

;=======================================================================
; sys_thread_exit — SYS_THREAD_EXIT (205) — end this thread, not the process
;   In : EBX = status
;
; The thread becomes a zombie its joiner collects with SYS_WAITPID, and gives
; back what only it owns: its kernel stack and its thread-local blocks. The
; process's address space, descriptors and handles stay, because its other
; threads are still using them.
;
; Two cases are not a thread exit at all. Called by the group's leader, there is
; no one left to outlive it, and called by the last live thread - a process
; whose every other thread has already exited - nothing would be left to run, so
; both leave through exit() and take the process down properly.
;=======================================================================
sys_thread_exit:
        mov [thread_exit_code], ebx
        call sched_get_current_task
        test eax, eax
        jz .ste_process                 ; no task: the shell's direct launch
        mov edi, eax
        mov eax, [edi + TCB_TGID]
        cmp eax, [edi + TCB_PID]
        je .ste_process                 ; the leader: exit() semantics

        ; Is any other thread of this process still alive?
        mov edx, [edi + TCB_TGID]
        mov ebx, task_table
        xor ecx, ecx
.ste_peers:
        cmp ecx, MAX_TASKS
        jge .ste_process                ; no: the process ends with this thread
        cmp dword [ebx + TCB_STATE], TASK_FREE
        je .ste_peer_next
        cmp dword [ebx + TCB_STATE], TASK_ZOMBIE
        je .ste_peer_next
        cmp ebx, edi
        je .ste_peer_next
        cmp [ebx + TCB_TGID], edx
        jne .ste_peer_next
        jmp .ste_thread
.ste_peer_next:
        add ebx, TCB_SIZE
        inc ecx
        jmp .ste_peers

.ste_thread:
        ; Leave the kernel stack this thread owns before it is released.
        mov esp, KERNEL_STACK
        call sched_exit_thread
        call sched_force_switch
        jmp shell_main

.ste_process:
        mov ebx, [thread_exit_code]
        jmp sys_exit

thread_exit_code: dd 0

;-----------------------------------------------------------------------
; sched_find_thread - the TCB of another thread of the calling process
;   In : EBX = thread id, EDI = the caller's TCB
;   Out: EDI = that thread's TCB, CF clear
;        CF set - no live thread of this process has that id
;
; The leader is not a thread for these calls: detaching or cancelling a process
; is not what a thread does to itself, and the leader's TCB only leaves through
; exit(). A tiered check, so a stale id cannot reach a recycled slot: the slot
; must be live, share the caller's group, and not be the group's leader.
;-----------------------------------------------------------------------
sched_find_thread:
        push eax
        push ecx
        push edx
        mov eax, [edi + TCB_TGID]           ; the caller's process
        mov edx, task_table
        xor ecx, ecx
.sft_loop:
        cmp ecx, MAX_TASKS
        jge .sft_no
        cmp [edx + TCB_PID], ebx
        jne .sft_next
        cmp dword [edx + TCB_STATE], TASK_FREE
        je .sft_no
        cmp dword [edx + TCB_STATE], TASK_ZOMBIE
        je .sft_no
        cmp [edx + TCB_TGID], eax
        jne .sft_no
        cmp ebx, eax                        ; the group's leader
        je .sft_no
        mov edi, edx
        clc
        jmp .sft_out
.sft_next:
        add edx, TCB_SIZE
        inc ecx
        jmp .sft_loop
.sft_no:
        stc
.sft_out:
        pop edx
        pop ecx
        pop eax
        ret

;-----------------------------------------------------------------------
; sys_thread_detach - the thread will never be joined (206)
;   In : EBX = thread id
;   Out: EAX = 0, or -1 when no such thread is in this process
;
; The flag is read where a thread's death is published: a detached thread's TCB
; is recycled instead of left as a zombie, so nothing accumulates. Its stack is
; a mapping of the process and is released with the process; a program that
; detaches many threads can unmap the stack itself once the thread is done.
;
; The dispatcher jumps into a handler, so every one of these ends with iretd -
; a ret would return into an interrupt frame that is not a call frame.
;-----------------------------------------------------------------------
sys_thread_detach:
        pushad
        call sched_get_current_task
        test eax, eax
        jz .std_fail
        mov edi, eax
        call sched_find_thread
        jc .std_fail
        or dword [edi + TCB_TFLAGS], TFLAG_DETACHED
        mov dword [esp + 28], 0
        popad
        iretd
.std_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_thread_setprio - the priority the run queue already orders by (207)
;   In : EBX = thread id, ECX = priority (PRIO_HIGH..PRIO_IDLE)
;   Out: EAX = the priority it had, or -1
;
; Returning the old value makes the call testable without a second syscall, and
; the scheduler scans by priority on every pick, so the field is all it takes.
;-----------------------------------------------------------------------
sys_thread_setprio:
        pushad
        mov [.stp_prio], ecx
        cmp ecx, PRIO_IDLE
        ja .stp_fail
        call sched_get_current_task
        test eax, eax
        jz .stp_fail
        mov edi, eax
        call sched_find_thread
        jc .stp_fail
        mov ecx, [edi + TCB_PRIORITY]
        mov [.stp_old], ecx
        mov ecx, [.stp_prio]
        mov [edi + TCB_PRIORITY], ecx
        mov eax, [.stp_old]
        mov [esp + 28], eax
        popad
        iretd
.stp_fail:
        mov dword [esp + 28], -1
        popad
        iretd
.stp_prio: dd 0
.stp_old:  dd 0

;-----------------------------------------------------------------------
; sys_thread_cancel - ask a thread to end (208)
;   In : EBX = thread id
;   Out: EAX = 0, or -1
;
; Cancellation is a request the thread observes, not an interruption from
; outside: no instruction stream is stopped mid-way, because a task torn down
; in the middle of a kernel call is where lifetime bugs live. The thread ends
; when it asks (SYS_TESTCANCEL, which the C library calls at its cancellation
; points) or when it returns from whatever it is doing.
;-----------------------------------------------------------------------
sys_thread_cancel:
        pushad
        call sched_get_current_task
        test eax, eax
        jz .sca_fail
        mov edi, eax
        call sched_find_thread
        jc .sca_fail
        or dword [edi + TCB_TFLAGS], TFLAG_CANCEL
        mov dword [esp + 28], 0
        popad
        iretd
.sca_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;-----------------------------------------------------------------------
; sys_thread_testcancel - has this thread been asked to end? (209)
;   Out: EAX = 1 and the request cleared, or 0
;
; A cancellation point: the C library turns a 1 into an exit with the status
; PTHREAD_CANCELED, so a joiner sees a cancelled thread rather than a thread
; that returned a number nobody chose.
;-----------------------------------------------------------------------
sys_thread_testcancel:
        pushad
        call sched_get_current_task
        test eax, eax
        jz .stc_none
        test dword [eax + TCB_TFLAGS], TFLAG_CANCEL
        jz .stc_none
        and dword [eax + TCB_TFLAGS], ~TFLAG_CANCEL
        mov dword [esp + 28], 1
        popad
        iretd
.stc_none:
        mov dword [esp + 28], 0
        popad
        iretd

;---------------------------------------
; sched_exit_thread - retire one thread, keeping its process
;   In : EDI = that thread's TCB, [thread_exit_code] = its status
;
; The caller has already moved to the shared kernel stack. What is released here
; is only what the thread alone owned; the TCB stays as a zombie, holding the
; status, until a join collects it or the process ends.
;---------------------------------------
sched_exit_thread:
        pushad
        mov [.set_tcb], edi
        call tls_release_thread
        mov edi, [.set_tcb]
        mov eax, [edi + TCB_KSTACK]
        test eax, eax
        jz .set_zombie
        sub eax, 4096
        call pmm_free_page
        mov dword [edi + TCB_KSTACK], 0

.set_zombie:
        mov edi, [.set_tcb]
        mov dword [edi + TCB_STATE], TASK_ZOMBIE
        mov dword [edi + TCB_ESP], 0
        mov eax, [thread_exit_code]
        mov [edi + TCB_EXIT_CODE], eax
        dec dword [task_count]

        ; --- Publish one join status, not one copy per waiter. ---
        ; EBP holds the detached flag, ECX whether a waiter consumed the
        ; status. The exiting thread is on KERNEL_STACK already.
        mov ebp, [edi + TCB_TFLAGS]
        mov esi, [edi + TCB_PID]
        mov edi, task_table
        xor edx, edx
        xor ecx, ecx
.set_wake:
        cmp edx, MAX_TASKS
        jge .set_done
        cmp dword [edi + TCB_STATE], TASK_BLOCKED
        jne .set_wake_next
        mov ebx, [edi + TCB_WAIT_PID]
        cmp ebx, esi
        je .set_wake_found
        cmp ebx, -1                     ; any joinable task?
        jne .set_wake_next
        test ebp, TFLAG_DETACHED
        jnz .set_wake_next
        test ecx, ecx
        jnz .set_wake_next
.set_wake_found:
        ; A detach can race a blocked join; it must wake with an error.
        ; A second exact-id waiter also receives -1, not a duplicate status.
        mov eax, -1
        test ebp, TFLAG_DETACHED
        jnz .set_wake_return
        test ecx, ecx
        jnz .set_wake_return
        mov eax, [thread_exit_code]
        mov ecx, 1
.set_wake_return:
        mov dword [edi + TCB_WAIT_PID], 0
        mov ebx, [edi + TCB_ESP]
        mov [ebx + 28], eax             ; EAX slot of the waiter's pushad frame
        mov dword [edi + TCB_STATE], TASK_READY
.set_wake_next:
        add edi, TCB_SIZE
        inc edx
        jmp .set_wake
.set_done:
        ; The blocked join already reaped this exit, so retaining the
        ; zombie would leak a slot for the life of the process. Preserve
        ; uncollected joinable statuses; detached zombies are recycled by
        ; sched_create_task/sys_clone after the thread has switched away.
        test ecx, ecx
        jz .set_return
        mov edi, [.set_tcb]
        mov dword [edi + TCB_STATE], TASK_FREE
        mov dword [edi + TCB_PID], 0
.set_return:
        popad
        ret
.set_tcb: dd 0

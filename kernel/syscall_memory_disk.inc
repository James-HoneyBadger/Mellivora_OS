sys_malloc:
        test ebx, ebx
        jz   .malloc_bad
        cmp  ebx, USER_PTR_MAX
        ja   .malloc_bad
        mov  eax, ebx
        add  eax, 4095
        jc   .malloc_bad                ; page rounding wrapped 32 bits
        shr  eax, 12
        cmp  eax, VM_MAX_PAGES
        ja   .malloc_bad
        mov  ecx, eax
        mov  edx, PROT_READ | PROT_WRITE
        call vm_map_anon                ; EAX = base address or 0
        iretd
.malloc_bad:
        xor  eax, eax                   ; 0 = allocation failure
        iretd

;---------------------------------------
; SYS_FREE (20): release a block from SYS_MALLOC
; EBX = pointer returned by SYS_MALLOC
; ECX = size in bytes (accepted for ABI compatibility; ignored)
; Returns: EAX = 0, or -1 when the pointer is not the base of a block
;
; The whole area is released: malloc always hands back an area base, so a
; pointer into the middle of a block is rejected rather than unmapped
; partially. Freeing drops the frames through their reference count, so a
; forked child keeps its own copy.
;---------------------------------------
sys_free:
        cmp  ebx, PROGRAM_BASE
        jb   .free_bad
        mov  eax, ebx
        call vm_find_area
        test eax, eax
        jz   .free_bad
        cmp  ebx, [eax + VMA_START]
        jne  .free_bad
        mov  esi, eax
        call vm_release_area
        xor  eax, eax
        iretd
.free_bad:
        mov  eax, -1
        iretd

;---------------------------------------
; SYS_REALLOC (79): Reallocate memory block
; EBX = original pointer (0 = fresh alloc)
; ECX = new size in bytes
; EDX = old size in bytes (for copy)
; Returns: EAX = new pointer (0 on failure)
;
; Alloc new, copy, free old - all through the same demand-zero path as
; SYS_MALLOC, so the copy reads and the free releases ordinary user areas.
;---------------------------------------
sys_realloc:
        pushad
        cmp  ecx, USER_PTR_MAX
        ja   .realloc_bad
        test ecx, ecx
        jz   .realloc_bad
        mov  [.ra_ptr], ebx
        mov  [.ra_newsize], ecx
        mov  [.ra_oldsize], edx

        mov  eax, ecx
        add  eax, 4095
        jc   .realloc_bad
        shr  eax, 12
        cmp  eax, VM_MAX_PAGES
        ja   .realloc_bad
        mov  ecx, eax
        mov  edx, PROT_READ | PROT_WRITE
        call vm_map_anon
        test eax, eax
        jz   .realloc_bad
        mov  [.ra_new], eax

        ; Copy min(old_size, new_size) bytes. A fresh allocation (EBX = 0)
        ; has nothing to copy.
        mov  ecx, [.ra_oldsize]
        cmp  ecx, [.ra_newsize]
        jbe  .ra_len_ok
        mov  ecx, [.ra_newsize]
.ra_len_ok:
        test ecx, ecx
        jz   .ra_free_old
        mov  esi, [.ra_ptr]
        test esi, esi
        jz   .ra_free_old
        mov  edi, [.ra_new]
        cld
        rep  movsb

.ra_free_old:
        mov  ebx, [.ra_ptr]
        test ebx, ebx
        jz   .ra_done
        cmp  ebx, PROGRAM_BASE
        jb   .ra_done
        mov  eax, ebx
        call vm_find_area
        test eax, eax
        jz   .ra_done
        cmp  ebx, [eax + VMA_START]
        jne  .ra_done                   ; not a block base: leave it alone
        mov  esi, eax
        call vm_release_area

.ra_done:
        mov  eax, [.ra_new]
        mov  [esp + 28], eax
        popad
        iretd
.realloc_bad:
        mov  dword [esp + 28], 0        ; 0 = no block
        popad
        iretd
.ra_ptr:      dd 0
.ra_newsize:  dd 0
.ra_oldsize:  dd 0
.ra_new:      dd 0

;---------------------------------------
; SYS_DISK_READ (22): Raw disk read
; EBX = LBA (low 32 bits), ECX = sector count, EDX = dest buffer
; Returns: EAX = 0 on success, -1 on error
;---------------------------------------
sys_disk_read:
        ; Deny raw disk access to ring 3. The program_running flag is not a
        ; privilege check: a background task has it clear and could read the
        ; raw disk. Use the CPL in the interrupt frame instead.
        mov eax, [esp + 4]      ; CS pushed by INT
        and eax, 3
        cmp eax, 3
        je .dread_denied
        push edi
        mov eax, ebx
        mov edi, edx
        call ata_read_sectors
        pop edi
        jc .dread_err
        xor eax, eax
        iretd
.dread_denied:
.dread_err:
        mov eax, -1
        iretd

;---------------------------------------
; sys_disk_write: Raw disk write (kernel-internal, no user syscall slot)
; EBX = LBA (low 32 bits), ECX = sector count, EDX = source buffer
; Returns: EAX = 0 on success, -1 on error
;---------------------------------------
sys_disk_write:
        ; Deny raw disk access from user programs (ring 3)
        cmp byte [program_running], 1
        je .dwrite_denied
        push esi
        mov eax, ebx
        mov esi, edx
        call ata_write_sectors
        pop esi
        jc .dwrite_err
        xor eax, eax
        iretd
.dwrite_denied:
.dwrite_err:
        mov eax, -1
        iretd

;---------------------------------------
; SYS_SBRK (23): Adjust program break
; EBX = increment (can be negative)
; Returns: EAX = old program break on success, -1 on failure
;---------------------------------------
sys_sbrk:
        pushad
        ; Find current running task
        call sched_get_current_task
        test eax, eax
        jz .sbrk_fail           ; Should not happen for user task

        mov edi, eax            ; EDI = TCB
        mov eax, [edi + TCB_BRK]
        test eax, eax
        jnz .sbrk_have_brk
        mov eax, PROGRAM_BASE + 0x1000  ; no break recorded yet
.sbrk_have_brk:
        mov [sys_sbrk.old_brk], eax

        ; Calculate the new break, then keep it inside the program window and
        ; clear of the user stack: the heap grows up towards the stack.
        mov edx, eax            ; EDX = old break
        add eax, ebx            ; EAX = new break
        mov ecx, PROGRAM_BASE + 0x1000
        cmp eax, ecx
        jb .sbrk_fail
        ; The heap stops at the stack region: everything above it belongs to
        ; the guarded user stack, which grows on demand.
        mov ecx, USER_STACK_BASE
        cmp eax, ecx
        ja .sbrk_fail

        ; Zero the newly exposed range so a grown heap never exposes stale
        ; bytes from whatever ran in this window before.
        cmp eax, edx
        jbe .sbrk_commit
        mov [sys_sbrk.new_brk], eax
        mov edi, edx
        mov ecx, eax
        sub ecx, edx
        xor eax, eax
        cld
        rep stosb
        mov eax, [sys_sbrk.new_brk]

.sbrk_commit:
        ; Re-find the TCB: the zeroing loop clobbered EDI/ECX.
        mov ebx, eax
        call sched_get_current_task
        test eax, eax
        jz .sbrk_fail
        mov [eax + TCB_BRK], ebx

        ; Syscall results are returned through the pushad frame, not EAX:
        ; popad restores the caller's register set.
        mov eax, [sys_sbrk.old_brk]
        mov [esp + 28], eax
        popad
        iretd

.sbrk_fail:
        mov dword [esp + 28], -1
        popad
        iretd

.old_brk: dd 0
.new_brk: dd 0

;=======================================================================
; v9.0 Stub syscall handlers (104-115)
; Full implementations land in later phases (Phases 2, 5).
; All return EAX = -1 (ENOSYS) until implemented.
;=======================================================================

; 104 SYS_DEFRAG — implemented in kernel/hbfs.inc
; sys_defrag label defined there; forward reference resolved at link time.

; 105 SYS_TLS_CONNECT — implemented in kernel/net.inc (v9.0).
; Forward reference resolved at link time.

; 106-111 SYS_AUDIO_RECORD_* and SYS_AUDIO_OPEN/WRITE/CLOSE
; All implemented in kernel/ac97.inc (v9.0).
; Forward references resolved at link time by NASM include order.

; 112-115 SYS_MSGQ_* — POSIX message queues implemented in kernel/ipc.inc (v9.0).
; The label aliases below are removed; syscall table (dd sys_msgq_create etc.)
; resolves directly to the functions defined in ipc.inc.
; (No stubs needed — ipc.inc defines: sys_msgq_create, sys_msgq_send,
;  sys_msgq_recv, sys_msgq_close with full iretd handlers.)


;-----------------------------------------------------------------------
; sys_log_write (202) - write one record to Chronicle
;   In : EBX = level (0 error, 1 warning, 2 info, 3 debug), ECX = text
;   Out: EAX = 0, or -1 when the text is not a user pointer
;
; Chronicle was reachable only from the kernel: drivers logged, a program could
; not. This is the door, and it is the same ring the boot messages go into, so
; `chronicle` shows an application's records beside the drivers'.
;-----------------------------------------------------------------------

cmd_cd_internal:
        pushad

        ; Check for empty argument
        cmp byte [esi], 0
        je .cd_fail

        ; Check for "cd -" (return to previous directory)
        cmp byte [esi], '-'
        jne .cd_not_dash
        cmp byte [esi + 1], 0
        jne .cd_not_dash
        cmp byte [prev_dir_valid], 0
        je .cd_no_prev
        ; Restore previous directory state directly
        mov eax, [prev_dir_lba]
        mov [current_dir_lba], eax
        mov eax, [prev_dir_sects]
        mov [current_dir_sects], eax
        mov eax, [prev_dir_depth]
        mov [dir_depth], eax
        mov esi, prev_dir_name
        mov edi, current_dir_name
        call str_copy
        mov esi, prev_dir_stack
        mov edi, dir_stack
        mov ecx, DIR_STACK_MAX * DIR_STACK_ENTRY_SIZE
        rep movsb
        ; Print new path
        mov edi, path_search_buf
        call build_cwd_path
        mov esi, path_search_buf
        call vga_print
        mov al, 0x0A
        call vga_putchar
        mov dword [esp + 28], 0
        popad
        ret
.cd_no_prev:
        call vga_set_error
        mov esi, msg_no_prev_dir
        call vga_print
        call vga_reset_color
        mov dword [esp + 28], 0  ; Not a failure — just informational
        popad
        ret
.cd_not_dash:

        ; Check for "cd /" (absolute root)
        cmp byte [esi], '/'
        jne .cd_check_dotdot
        cmp byte [esi + 1], 0
        je .cd_goto_root
        ; Absolute path like /a/b/c: go to root first, then resolve rest
        inc esi
        call .cd_reset_to_root
        jmp .cd_resolve_path

.cd_check_dotdot:
        ; Check for ".."
        cmp byte [esi], '.'
        jne .cd_resolve_path
        cmp byte [esi + 1], '.'
        jne .cd_resolve_path
        ; Could be ".." or "../something"
        cmp byte [esi + 2], 0
        je .cd_parent
        cmp byte [esi + 2], '/'
        je .cd_parent_continue
        jmp .cd_resolve_path    ; Not "..", just a name starting with ".."

.cd_parent:
        ; cd .. - go up one level
        call .cd_pop_stack
        mov dword [esp + 28], 0
        popad
        ret

.cd_parent_continue:
        ; "../something" - go up, then resolve rest
        call .cd_pop_stack
        add esi, 3              ; skip "../"
        jmp .cd_resolve_path

.cd_goto_root:
        call .cd_reset_to_root
        mov dword [esp + 28], 0
        popad
        ret

; Resolve a (possibly multi-component) relative path
; ESI = remaining path components like "a/b/c"
.cd_resolve_path:
        ; Extract next path component (up to '/' or null)
        mov edi, filename_buf
        xor ecx, ecx
.cd_copy_component:
        lodsb
        cmp al, '/'
        je .cd_component_end
        cmp al, 0
        je .cd_component_last
        stosb
        inc ecx
        cmp ecx, HBFS_MAX_FILENAME
        jl .cd_copy_component
.cd_component_end:
        mov byte [edi], 0
        cmp ecx, 0
        je .cd_resolve_path     ; empty component (double slash), skip it
        ; Check for ".." as intermediate component
        cmp byte [filename_buf], '.'
        jne .cd_comp_enter
        cmp byte [filename_buf + 1], 0
        je .cd_resolve_path     ; "." = current dir, skip it
        cmp byte [filename_buf + 1], '.'
        jne .cd_comp_enter
        cmp byte [filename_buf + 2], 0
        jne .cd_comp_enter
        ; ".." component - go up one level
        call .cd_pop_stack
        jmp .cd_resolve_path
.cd_comp_enter:
        ; Named directory component - enter it
        push esi                ; save remaining path
        call .cd_enter_subdir
        pop esi
        jc .cd_fail             ; subdirectory not found
        jmp .cd_resolve_path    ; process next component

.cd_component_last:
        mov byte [edi], 0
        cmp ecx, 0
        je .cd_success          ; trailing slash, already done
        ; Check for "." or ".." as final component
        cmp byte [filename_buf], '.'
        jne .cd_enter_last
        cmp byte [filename_buf + 1], 0
        je .cd_success          ; "." = current dir, done
        cmp byte [filename_buf + 1], '.'
        jne .cd_enter_last
        cmp byte [filename_buf + 2], 0
        jne .cd_enter_last
        call .cd_pop_stack
        jmp .cd_success

.cd_enter_last:
        call .cd_enter_subdir
        jc .cd_fail

.cd_success:
        mov dword [esp + 28], 0
        popad
        ret

.cd_fail:
        mov dword [esp + 28], -1
        popad
        ret

; Enter a subdirectory by name (filename_buf)
; Pushes current dir onto stack, switches to new dir
; Returns CF set on failure
.cd_enter_subdir:
        ; Guard: VFS virtual dirs are flat — no further cd inside them
        cmp dword [current_dir_lba], 0xFFFFFFFF
        jne .cdes_guard_ok
        stc
        ret
.cdes_guard_ok:
        ; HBFS lookup in current directory
        call hbfs_load_root_dir
        push esi
        mov esi, filename_buf
        call hbfs_find_file
        pop esi
        jc  .cdes_not_hbfs      ; not found in HBFS → check VFS mounts
        ; HBFS found: must be a directory
        cmp byte [edi + DIRENT_TYPE], FTYPE_DIR
        je  .cdes_enter_hbfs_jmp ; unconditional near jump
        stc
        ret
.cdes_enter_hbfs_jmp:
        jmp .cdes_enter_hbfs

.cdes_not_hbfs:
        ; Check VFS mount points: only accessible directly from root
        cmp dword [dir_depth], 0
        je  .cdes_vfs_name_check
        stc
        ret

.cdes_vfs_name_check:
        ; Any mount point that is not the volume's own file system is a virtual
        ; directory: proc, dev and tmp were hard-coded here, which left a share
        ; mounted from another machine unreachable by `cd`.
        mov edi, .cdes_vfs_scratch
        mov al, '/'
        stosb
        mov esi, filename_buf
        mov ecx, 250
.cdes_vfs_build:
        lodsb
        stosb
        test al, al
        jz .cdes_vfs_built
        dec ecx
        jnz .cdes_vfs_build
        xor al, al
        stosb
.cdes_vfs_built:
        mov ebx, .cdes_vfs_scratch
        call vfs_route
        test eax, eax
        jz .cdes_vfs_no
        cmp byte [eax + VFS_MT_TYPE], VFS_FS_HBFS
        je .cdes_vfs_no
        jmp .cdes_enter_vfs
.cdes_vfs_no:
        stc
        ret
.cdes_vfs_scratch: times 260 db 0

.cdes_enter_vfs:
        ; Push root state onto dir_stack[0] and mark entry as virtual
        mov eax, [dir_depth]    ; = 0
        imul eax, DIR_STACK_ENTRY_SIZE
        lea ebx, [dir_stack + eax]
        cli
        mov eax, [current_dir_lba]
        mov [ebx], eax
        mov eax, [current_dir_sects]
        mov [ebx + 4], eax
        push esi
        lea edi, [ebx + 8]
        mov esi, current_dir_name   ; "/" at root
.cd_vfs_push_nm:
        lodsb
        stosb
        cmp al, 0
        jne .cd_vfs_push_nm
        pop esi
        inc dword [dir_depth]
        mov dword [current_dir_lba],   0xFFFFFFFF  ; VFS sentinel
        mov dword [current_dir_sects], 0
        push esi
        mov esi, filename_buf
        mov edi, current_dir_name
.cd_vfs_cur_nm:
        lodsb
        stosb
        cmp al, 0
        jne .cd_vfs_cur_nm
        pop esi
        sti
        clc
        ret                     ; success — no ata_read_sectors for virtual dir

.cdes_enter_hbfs:
        ; Push current directory onto stack
        mov eax, [dir_depth]
        cmp eax, DIR_STACK_MAX
        jne .cdes_hbfs_push_ok
        stc
        ret
.cdes_hbfs_push_ok:
        push edi                ; save dir entry pointer
        imul eax, DIR_STACK_ENTRY_SIZE
        lea ebx, [dir_stack + eax]
        cli
        mov eax, [current_dir_lba]
        mov [ebx], eax
        mov eax, [current_dir_sects]
        mov [ebx + 4], eax
        push esi
        lea edi, [ebx + 8]
        mov esi, current_dir_name
.cd_push_name:
        lodsb
        stosb
        cmp al, 0
        jne .cd_push_name
        pop esi
        inc dword [dir_depth]
        pop edi                 ; restore dir entry pointer

        ; Switch to new directory
        mov eax, [edi + DIRENT_START_BLOCK]
        shl eax, 3              ; blocks to sectors
        add eax, HBFS_DATA_START
        mov [current_dir_lba], eax
        mov eax, [edi + DIRENT_BLOCK_COUNT]
        shl eax, 3
        mov [current_dir_sects], eax

        ; Copy directory name
        push esi
        mov esi, edi            ; entry name
        mov edi, current_dir_name
.cd_ent_name:
        lodsb
        stosb
        cmp al, 0
        jne .cd_ent_name
        pop esi
        sti

        ; Load the new directory through the one door that owns hbfs_dir_buf.
        ; It verifies the run, refreshes the write shadow and, above all, moves
        ; the directory cache tag. Reading the blocks straight into the buffer
        ; left the tag naming the *parent*, so the next load hit the cache and
        ; searched the parent's buffer as if it were the child: after one cd
        ; into a subdirectory, every later lookup in that filesystem failed.
        ; The load's CF is the caller's: a directory that cannot be read is not
        ; a directory that was entered.
        call hbfs_load_root_dir
        ret

.cd_vname_proc: db "proc", 0
.cd_vname_dev:  db "dev",  0
.cd_vname_tmp:  db "tmp",  0

; Pop one level from the directory stack (cd ..)
; If already at root, do nothing
.cd_pop_stack:
        mov eax, [dir_depth]
        cmp eax, 0
        je .cd_pop_done         ; already at root

        cli                     ; protect dir state from Ctrl+C
        dec eax
        mov [dir_depth], eax

        ; Calculate stack entry address
        imul eax, DIR_STACK_ENTRY_SIZE
        lea ebx, [dir_stack + eax]

        ; Restore parent directory state
        mov eax, [ebx]
        mov [current_dir_lba], eax
        mov eax, [ebx + 4]
        mov [current_dir_sects], eax

        ; Copy parent name back
        push esi
        lea esi, [ebx + 8]
        mov edi, current_dir_name
.cd_pop_name:
        lodsb
        stosb
        cmp al, 0
        jne .cd_pop_name
        pop esi
        sti                     ; dir state consistent

.cd_pop_done:
        ret

; Reset to root directory and clear stack
.cd_reset_to_root:
        mov dword [current_dir_lba], HBFS_ROOT_DIR_START
        mov dword [current_dir_sects], HBFS_ROOT_DIR_SECTS
        mov byte [current_dir_name], '/'
        mov byte [current_dir_name + 1], 0
        mov dword [dir_depth], 0
        ret

;=======================================================================
; NEW SYSCALL HANDLERS
;=======================================================================

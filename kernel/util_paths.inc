skip_flag_words:
        push eax
        push ecx
.sfw_space:
        cmp byte [esi], ' '
        jne .sfw_check
        inc esi
        jmp .sfw_space
.sfw_check:
        cmp byte [esi], '-'
        jne .sfw_done
        cmp byte [esi + 1], 0           ; a lone '-' is not a flag
        je .sfw_done
        cmp byte [esi + 1], ' '
        je .sfw_done
.sfw_word:
        cmp byte [esi], 0
        je .sfw_done
        cmp byte [esi], ' '
        je .sfw_space
        inc esi
        jmp .sfw_word
.sfw_done:
        pop ecx
        pop eax
        ret

;-----------------------------------------------------------------------
; Path splitting for commands that act on a name inside a directory
;
; `touch /a/b` and `mkdir /a/b` name a file inside /a, not a file whose name
; is the whole string. Splitting here lets such a command enter the directory
; and then work on a bare name, so the entry it creates can be found again.
;
;   In : ESI = path (the command tail)
;   Out: path_dir_buf  = directory part ("" = current dir, "/" = root)
;        path_base_buf = final component
;-----------------------------------------------------------------------
path_split:
        pushad
        mov edi, path_base_buf
        mov ecx, 255
        call copy_word_n

        ; A trailing slash names the directory itself: "a/" -> "a"
.ps_strip:
        mov esi, path_base_buf
        xor ecx, ecx
.ps_strip_len:
        cmp byte [esi + ecx], 0
        je .ps_strip_have
        inc ecx
        jmp .ps_strip_len
.ps_strip_have:
        cmp ecx, 1
        jbe .ps_split
        cmp byte [esi + ecx - 1], '/'
        jne .ps_split
        dec ecx
        mov byte [esi + ecx], 0
        jmp .ps_strip

.ps_split:
        ; Last '/' separates the directory from the name
        xor ebx, ebx                    ; EBX = path length
.ps_len:
        cmp byte [esi + ebx], 0
        je .ps_find_slash
        inc ebx
        jmp .ps_len
.ps_find_slash:
        mov ecx, ebx
        mov edx, -1                     ; EDX = index of last '/'
.ps_scan:
        test ecx, ecx
        jz .ps_have_slash
        dec ecx
        cmp byte [esi + ecx], '/'
        jne .ps_scan
        mov edx, ecx
.ps_have_slash:
        cmp edx, -1
        je .ps_no_dir

        mov ecx, edx
        test ecx, ecx
        jnz .ps_copy_dir
        ; "/name": the directory part is the root
        mov byte [path_dir_buf], '/'
        mov byte [path_dir_buf + 1], 0
        jmp .ps_move_name
.ps_copy_dir:
        mov esi, path_base_buf
        mov edi, path_dir_buf
        rep movsb
        mov byte [edi], 0
.ps_move_name:
        mov esi, path_base_buf
        add esi, edx
        inc esi
        mov edi, path_base_buf
        call str_copy
        popad
        ret

.ps_no_dir:
        mov byte [path_dir_buf], 0
        popad
        ret

;-----------------------------------------------------------------------
; Enter the directory path_split found, remembering the caller's directory.
; Pair with path_leave. path_enter leaves the cwd untouched when the path
; had no directory part.
;   Out: EAX = 0 entered (or nothing to enter), -1 not a directory,
;             -2 not enterable for this purpose (a virtual read-only dir)
;-----------------------------------------------------------------------
path_enter:
        pushad
        call path_save_cwd
        cmp byte [path_dir_buf], 0
        je .pe_ok
        mov esi, path_dir_buf
        call cmd_cd_internal
        cmp eax, 0
        jne .pe_failed
        ; Virtual directories (proc/dev/tmp) have no HBFS blocks behind them:
        ; a command that would act on an entry there has nothing to act on.
        cmp dword [current_dir_lba], 0xFFFFFFFF
        jne .pe_ok
        call path_restore_cwd
        mov dword [esp + 28], -2
        popad
        ret
.pe_failed:
        ; A failed multi-component cd can sit in a half-entered directory
        call path_restore_cwd
        mov dword [esp + 28], -1
        popad
        ret
.pe_ok:
        mov dword [esp + 28], 0
        popad
        ret

path_leave:
        call path_restore_cwd
        ret

;-----------------------------------------------------------------------
; hbfs_create_path - create an empty file at a virtual path
;   In : EBX = path, EDX = file type (FTYPE_*)
;   Out: EAX = 0 on success, -1 on failure
;
; hbfs_create_file only knows a name in the current directory, which is why
; "touch /a/b.txt" used to store an entry called "/a/b.txt" in whatever
; directory it was already in - a name nothing could then open. This splits the
; path, enters the directory the way the shell's own commands do, and creates
; the last component there.
;
; An existing name is left alone: this is the create half of open(O_CREAT), and
; open over an existing file is not an error.
;-----------------------------------------------------------------------
hbfs_create_path:
        pushad
        mov [.hcp_type], edx
        mov esi, ebx
        call path_split
        cmp byte [path_base_buf], 0
        je .hcp_fail
        call path_enter
        test eax, eax
        jnz .hcp_fail
        call hbfs_load_root_dir         ; same stale-buffer guard as hbfs_enter_path
        jc .hcp_fail

        mov esi, path_base_buf
        call hbfs_find_file
        jnc .hcp_exists                 ; there already: nothing to create

        mov esi, path_base_buf
        mov edi, PROGRAM_BASE           ; a real buffer, as the shell passes
        xor ecx, ecx                    ; empty
        mov edx, [.hcp_type]
        call hbfs_create_file
        pushfd
        call path_leave
        popfd
        jc .hcp_fail
        mov dword [esp + 28], 0
        popad
        ret
.hcp_exists:
        call path_leave
        mov dword [esp + 28], 0
        popad
        ret
.hcp_fail:
        call path_leave
        mov dword [esp + 28], -1
        popad
        ret
.hcp_type: dd 0


;-----------------------------------------------------------------------
; hbfs_truncate_path - empty a file at a virtual path, creating it if needed
;   In : EBX = path, EDX = file type
;   Out: EAX = 0 on success, -1 on failure
;-----------------------------------------------------------------------
hbfs_truncate_path:
        pushad
        mov [.htp_type], edx
        mov esi, ebx
        call path_split
        cmp byte [path_base_buf], 0
        je .htp_fail
        call path_enter
        test eax, eax
        jnz .htp_fail
        call hbfs_load_root_dir         ; same stale-buffer guard as hbfs_enter_path
        jc .htp_fail

        mov esi, path_base_buf
        call hbfs_find_file
        jc .htp_create
        call hbfs_delete_file_entry
.htp_create:
        mov  esi, path_base_buf
        mov  edi, PROGRAM_BASE
        xor  ecx, ecx
        mov  edx, [.htp_type]
        call hbfs_create_file
        pushfd
        popfd
        jc .htp_fail
        mov dword [esp + 28], 0
        popad
        ret
.htp_fail:
        call path_leave
        mov dword [esp + 28], -1
        popad
        ret
.htp_type: dd 0


;-----------------------------------------------------------------------
; hbfs_enter_path - enter the directory part of a virtual path
;   In : EBX = path
;   Out: EAX = 0 and path_base_buf holds the final component; the caller must
;        call path_leave when it is done with the directory.
;        EAX = -1 on failure (nothing entered).
;
; This is the missing half of every file call. hbfs_find_file_global searches
; the directory the shell is in (its comment says so), so "libc.txt" worked and
; "/libc.txt" did not - even when the file was in the root. The shell's own
; commands split the path and enter it themselves; a syscall had no way to, so
; open()/creat() on any absolute path failed with ENOENT on a file that was
; right there.
;-----------------------------------------------------------------------
hbfs_enter_path:
        pushad
        mov esi, ebx
        call path_split
        cmp byte [path_base_buf], 0
        je .hep_fail
        call path_enter
        test eax, eax
        jnz .hep_fail
        ; Ensure hbfs_dir_buf holds the entered (or current) directory. A PATH
        ; search cd's into each search directory and then restores only the
        ; cwd scalars, leaving the buffer named to the search directory; a
        ; relative lookup that followed would search the wrong entries. The
        ; load is a cache hit whenever the buffer is already current.
        call hbfs_load_root_dir
        jc .hep_fail
        mov dword [esp + 28], 0
        popad
        ret
.hep_fail:
        mov dword [esp + 28], -1
        popad
        ret

; Report why path_enter failed. EAX = the value it returned.
path_enter_report:
        pushad
        mov ebx, eax
        call vga_set_error
        cmp ebx, -2
        jne .per_missing
        mov esi, msg_path_virtual
        jmp .per_print
.per_missing:
        mov esi, msg_no_such_dir
.per_print:
        call vga_print
        call vga_reset_color
        popad
        ret

cmd_mkdir:
        pushad
        call path_split
        cmp byte [path_base_buf], 0
        je .mk_nospace
        call path_enter
        cmp eax, 0
        jne .mk_no_dir
        mov esi, path_base_buf
        call hbfs_mkdir
        jc .mk_fail
        mov esi, msg_dir_created
        call vga_print
        call path_leave
        popad
        ret
.mk_fail:
        ; Check if it already exists
        mov esi, path_base_buf
        call hbfs_load_root_dir
        call hbfs_find_file
        jc .mk_nospace_leave
        call vga_set_error
        mov esi, msg_already_exists
        call vga_print
        call vga_reset_color
        call path_leave
        popad
        ret
.mk_no_dir:
        call path_enter_report
        popad
        ret
.mk_nospace_leave:
        call path_leave
.mk_nospace:
        call vga_set_error
        mov esi, msg_write_err
        call vga_print
        call vga_reset_color
        popad
        ret

cmd_cd:
        pushad

        ; Save current CWD snapshot before changing directory
        mov eax, [current_dir_lba]
        mov [.cd_snap_lba], eax
        mov eax, [current_dir_sects]
        mov [.cd_snap_sects], eax
        mov eax, [dir_depth]
        mov [.cd_snap_depth], eax
        mov esi, current_dir_name
        mov edi, .cd_snap_name
        call str_copy
        mov esi, dir_stack
        mov edi, .cd_snap_stack
        mov ecx, DIR_STACK_MAX * DIR_STACK_ENTRY_SIZE
        rep movsb

        mov esi, [esp + 4]      ; restore original ESI from pushad frame
        call cmd_cd_internal
        cmp eax, -1             ; cmd_cd_internal returns 0 or -1 in EAX
        jne .cd_ok
        call vga_set_error
        mov esi, msg_not_found
        call vga_print
        call vga_reset_color
        jmp .cd_ret

.cd_ok:
        ; On success, commit snapshot as previous directory
        mov eax, [.cd_snap_lba]
        mov [prev_dir_lba], eax
        mov eax, [.cd_snap_sects]
        mov [prev_dir_sects], eax
        mov eax, [.cd_snap_depth]
        mov [prev_dir_depth], eax
        mov esi, .cd_snap_name
        mov edi, prev_dir_name
        call str_copy
        mov esi, .cd_snap_stack
        mov edi, prev_dir_stack
        mov ecx, DIR_STACK_MAX * DIR_STACK_ENTRY_SIZE
        rep movsb
        mov byte [prev_dir_valid], 1

.cd_ret:
        popad
        ret

; Local scratch for CWD snapshot (in BSS-like inline storage)
.cd_snap_lba:   dd 0
.cd_snap_sects: dd 0
.cd_snap_depth: dd 0
.cd_snap_name:  times 256 db 0
.cd_snap_stack: times DIR_STACK_MAX * DIR_STACK_ENTRY_SIZE db 0

cmd_pwd:
        pushad
        mov edi, path_search_buf
        call build_cwd_path
        mov esi, path_search_buf
        call vga_print
        mov al, 0x0A
        call vga_putchar
        popad
        ret

;---------------------------------------
; cmd_pushd - Push current dir and cd to argument
; ESI = directory argument (or empty to just swap)
;---------------------------------------
cmd_pushd:
        pushad

        ; Check stack not full
        mov eax, [pushd_count]
        cmp eax, PUSHD_MAX
        jge .pushd_full

        ; Calculate destination in pushd_stack
        imul eax, PUSHD_ENTRY_SIZE
        lea edi, [pushd_stack + eax]

        ; Save current CWD into pushd_stack[pushd_count]
        mov eax, [current_dir_lba]
        mov [edi], eax
        mov eax, [current_dir_sects]
        mov [edi + 4], eax
        mov eax, [dir_depth]
        mov [edi + 8], eax

        ; Copy name (256 bytes)
        push edi
        add edi, 12
        mov esi, current_dir_name
        mov ecx, 256
        rep movsb
        pop edi

        ; Copy dir_stack (4224 bytes)
        push edi
        add edi, 12 + 256
        mov esi, dir_stack
        mov ecx, DIR_STACK_MAX * DIR_STACK_ENTRY_SIZE
        rep movsb
        pop edi

        inc dword [pushd_count]

        ; Now cd to the argument
        popad
        pushad
        call skip_spaces
        cmp byte [esi], 0
        je .pushd_show          ; No arg = just push, show stack

        call cmd_cd
        jmp .pushd_show

.pushd_full:
        mov esi, msg_pushd_full
        call vga_print
        popad
        ret

.pushd_show:
        ; Print dirs listing
        call cmd_dirs_internal
        popad
        ret

;---------------------------------------
; cmd_popd - Pop top directory from stack and restore it
;---------------------------------------
cmd_popd:
        pushad

        ; Check stack not empty
        cmp dword [pushd_count], 0
        je .popd_empty

        dec dword [pushd_count]
        mov eax, [pushd_count]
        imul eax, PUSHD_ENTRY_SIZE
        lea esi, [pushd_stack + eax]

        ; Restore CWD from pushd_stack entry
        mov eax, [esi]
        mov [current_dir_lba], eax
        mov eax, [esi + 4]
        mov [current_dir_sects], eax
        mov eax, [esi + 8]
        mov [dir_depth], eax

        ; Restore name
        push esi
        add esi, 12
        mov edi, current_dir_name
        mov ecx, 256
        rep movsb
        pop esi

        ; Restore dir_stack
        add esi, 12 + 256
        mov edi, dir_stack
        mov ecx, DIR_STACK_MAX * DIR_STACK_ENTRY_SIZE
        rep movsb

        ; Print dirs listing
        call cmd_dirs_internal
        popad
        ret

.popd_empty:
        mov esi, msg_popd_empty
        call vga_print
        popad
        ret

;---------------------------------------
; cmd_dirs - Print the directory stack
;---------------------------------------
cmd_dirs:
        pushad
        call cmd_dirs_internal
        popad
        ret

;---------------------------------------
; cmd_dirs_internal - Print CWD then all pushd entries
;---------------------------------------
cmd_dirs_internal:
        pushad

        ; Print current directory first
        mov edi, path_search_buf
        call build_cwd_path
        mov esi, path_search_buf
        call vga_print

        ; Print pushd stack entries (top = most recent push)
        mov ecx, [pushd_count]
        test ecx, ecx
        jz .dirs_nl

.dirs_loop:
        dec ecx
        ; Print separator space
        mov al, ' '
        call vga_putchar

        ; Calculate entry address
        mov eax, ecx
        imul eax, PUSHD_ENTRY_SIZE
        lea ebx, [pushd_stack + eax]

        ; Build path from this saved state
        ; We need to reconstruct the path from depth + stack + name
        ; Simple approach: just print the saved name (leaf dir)
        ; For root, depth=0, print "/"
        cmp dword [ebx + 8], 0
        jne .dirs_has_depth

        ; Root directory
        mov al, '/'
        call vga_putchar
        jmp .dirs_next

.dirs_has_depth:
        ; Print "/" + saved dir name
        mov al, '/'
        call vga_putchar
        lea esi, [ebx + 12]
        call vga_print

.dirs_next:
        test ecx, ecx
        jnz .dirs_loop

.dirs_nl:
        mov al, 0x0A
        call vga_putchar
        popad
        ret

cmd_set_env:
        pushad
        cmp byte [esi], 0
        je .set_show
        ; The value may reference variables ($NAME, $1, $#...).
        mov edi, expand_buf
        call env_expand
        mov esi, expand_buf
        mov edi, env_temp_buf
.set_cp:
        lodsb
        cmp al, ' '
        je .set_space
        stosb
        cmp al, 0
        jne .set_cp
        jmp .set_check
.set_space:
        mov byte [edi], '='
        inc edi
.set_rest:
        lodsb
        stosb
        cmp al, 0
        jne .set_rest
.set_check:
        mov esi, env_temp_buf
        call env_set_str
        popad
        ret
.set_show:
        mov edi, env_table
        mov ecx, ENV_MAX
.set_loop:
        cmp byte [edi], 0
        je .set_skip
        push esi
        mov esi, edi
        call vga_print
        mov al, 0x0A
        call vga_putchar
        pop esi
.set_skip:
        add edi, ENV_ENTRY_SIZE
        loop .set_loop
        popad
        ret

cmd_unset_env:
        pushad
        call env_unset
        popad
        ret

;=======================================================================
; TAB COMPLETION
;=======================================================================

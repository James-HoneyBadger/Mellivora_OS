sys_beep:
        cmp ebx, 0
        je .beep_off
        call speaker_beep
        xor eax, eax
        iretd
.beep_off:
        call speaker_off
        xor eax, eax
        iretd

sys_date:
        push esi
        call rtc_read_time
        mov al, [rtc_sec]
        mov [ebx], al
        mov al, [rtc_min]
        mov [ebx + 1], al
        mov al, [rtc_hour]
        mov [ebx + 2], al
        mov al, [rtc_day]
        mov [ebx + 3], al
        mov al, [rtc_month]
        mov [ebx + 4], al
        mov al, [rtc_year]
        mov [ebx + 5], al
        movzx eax, byte [rtc_century]
        imul eax, 100
        movzx ecx, byte [rtc_year]
        add eax, ecx
        pop esi
        iretd

;---------------------------------------
; SYS_SETDATE - Set RTC date/time
; EBX = pointer to 6-byte buf: [sec, min, hour, day, month, year_2digit]
; ECX = century (e.g. 20 for 2000s)
; Returns: EAX = 0 on success
;---------------------------------------
sys_setdate:
        push esi
        mov eax, ebx
        mov ecx, 6
        call user_range_ok
        jc .ssd_bad
        mov al, [ebx]
        mov [rtc_sec], al
        mov al, [ebx + 1]
        mov [rtc_min], al
        mov al, [ebx + 2]
        mov [rtc_hour], al
        mov al, [ebx + 3]
        mov [rtc_day], al
        mov al, [ebx + 4]
        mov [rtc_month], al
        mov al, [ebx + 5]
        mov [rtc_year], al
        mov [rtc_century], cl
        call rtc_write_time
        xor eax, eax
        pop esi
        iretd
.ssd_bad:
        mov eax, -1
        pop esi
        iretd

;---------------------------------------
; sys_clipboard_copy - Copy data to clipboard
;   EBX = source buffer
;   ECX = length (max 16384)
; Returns: EAX = 0
;---------------------------------------
sys_clipboard_copy:
        ; Clamp length to the clipboard buffer size, then validate the source
        ; range before reading it.
        cmp ecx, 16384
        jbe .cc_ok
        mov ecx, 16384
.cc_ok:
        mov eax, ebx
        push ecx
        call user_range_ok
        pop ecx
        jc .cc_bad
        pushad
        mov [clipboard_len], ecx
        mov esi, ebx
        mov edi, clipboard_buf
        rep movsb
        popad
        xor eax, eax
        iretd
.cc_bad:
        mov eax, -1
        iretd

;---------------------------------------
; sys_clipboard_paste - Paste from clipboard
;   EBX = destination buffer
;   ECX = max length
; Returns: EAX = bytes copied
;---------------------------------------
sys_clipboard_paste:
        ; The destination is a caller buffer: validate what will be written.
        mov eax, ecx
        cmp eax, [clipboard_len]
        jbe .cp_len_ok
        mov eax, [clipboard_len]
.cp_len_ok:
        mov ecx, eax
        mov eax, ebx
        call user_range_ok
        jc .cp_bad
        pushad
        mov ecx, [clipboard_len]
        test ecx, ecx
        jz .cp_done
        ; Clamp to destination size (in EDX from original ECX)
        ; ECX already has clipboard_len; original max was in ECX before pushad
        mov eax, [esp + 24]     ; Original ECX (max len) from pushad frame
        cmp ecx, eax
        jbe .cp_copy
        mov ecx, eax
.cp_copy:
        mov esi, clipboard_buf
        mov edi, ebx
        push ecx
        rep movsb
        pop ecx
        mov [esp + 28], ecx     ; Return EAX = bytes copied
        popad
        iretd
.cp_done:
        mov dword [esp + 28], 0
        popad
        iretd
.cp_bad:
        mov eax, 0
        iretd

;---------------------------------------
; sys_notify - reserved retired notification ABI slot
;   EBX = text string pointer
;   EDX = color (0 = default blue)
; Returns: EAX = -1 (unsupported)
;---------------------------------------
sys_notify:
        mov eax, -1
        iretd

;---------------------------------------
; SYS_FILE_OPEN_DLG (58): Show file open dialog
; EBX = title string, EDX = type filter (0=all)
; Returns: EAX = 1 if selected (0 if cancelled)
;          ECX = pointer to fdlg_result (filename)
;---------------------------------------
sys_file_open_dlg:
sys_file_save_dlg:
        xor eax, eax
        xor ecx, ecx
        iretd

sys_chdir:
        push esi
        push edi
        mov eax, ebx
        call validate_user_ptr
        jc .scd_bad
        mov esi, ebx
        call cmd_cd_internal
        pop edi
        pop esi
        iretd
.scd_bad:
        pop edi
        pop esi
        mov eax, -1
        iretd

sys_getcwd:
        push esi
        push edi
        push ecx
        ; Build into the kernel scratch buffer, then copy the exact range to
        ; the caller. Building directly into EBX wrote a path of unknown
        ; length into an unvalidated ring-3 pointer.
        mov edi, path_search_buf
        call build_cwd_path
        mov esi, path_search_buf
        xor ecx, ecx
.sgc_len:
        cmp byte [esi + ecx], 0
        je .sgc_len_done
        inc ecx
        cmp ecx, 255
        jb .sgc_len
.sgc_len_done:
        inc ecx                 ; include NUL
        mov eax, ebx
        call user_range_ok
        jc .sgc_bad
        mov edi, ebx
        cld
        rep movsb
        xor eax, eax
        pop ecx
        pop edi
        pop esi
        iretd
.sgc_bad:
        pop ecx
        pop edi
        pop esi
        mov eax, -1
        iretd

sys_serial:
        push esi
        mov esi, ebx
        call serial_print
        pop esi
        xor eax, eax
        iretd

sys_serial_in:
        call serial_getchar
        movzx eax, al           ; 0x00-0xFE = valid char, 0xFF = no data
        cmp al, 0xFF
        jne .si_ok
        mov eax, -1             ; Return -1 (0xFFFFFFFF) when no data
.si_ok:
        iretd

;---------------------------------------
; sys_meminfo - Return memory information
; Returns: EAX = current free pages, EBX = initial free pages
;---------------------------------------
sys_meminfo:
        call pmm_count_free
        ; EAX = current free pages
        mov ebx, [total_free_pages]     ; initial count at boot
        iretd

sys_getenv:
        push esi
        push edi
        mov esi, ebx
        call env_get
        pop edi
        pop esi
        iretd

;---------------------------------------
; SYS_GETENV_SLOT (80): Return full env entry at slot index
; EBX = slot index (0..ENV_MAX-1)
; ECX = destination buffer (128 bytes)
; Returns: EAX = 0 on success (entry present), -1 on failure/empty
;---------------------------------------
sys_getenv_slot:
        pushad
        cmp ebx, ENV_MAX
        jge .sges_fail
        ; Compute address of slot
        mov eax, ebx
        imul eax, ENV_ENTRY_SIZE
        lea esi, [env_table + eax]
        ; Check if slot is occupied (first byte != 0)
        cmp byte [esi], 0
        je .sges_fail
        ; Validate the 128-byte destination before copying.
        mov edi, ecx
        mov eax, ecx
        mov ecx, ENV_ENTRY_SIZE
        call user_range_ok
        jc .sges_fail
        mov ecx, ENV_ENTRY_SIZE
        cld
        rep movsb
        mov dword [esp + 28], 0
        popad
        iretd
.sges_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;---------------------------------------
; dmesg_write_msg - Write a message to the dmesg ring buffer (kernel use)
; ESI = null-terminated string to log
;---------------------------------------
dmesg_write_msg:
        pushad
        ; Calculate destination slot: (dmesg_head % DMESG_ENTRIES) * DMESG_LINE_SIZE
        mov eax, [dmesg_head]
        xor edx, edx
        mov ecx, DMESG_ENTRIES
        div ecx
        ; edx = slot index
        imul edx, DMESG_LINE_SIZE
        lea edi, [dmesg_buf + edx]
        ; Copy string up to DMESG_LINE_SIZE-1 chars
        mov ecx, DMESG_LINE_SIZE - 1
.dw_copy:
        lodsb
        test al, al
        jz .dw_null
        stosb
        dec ecx
        jnz .dw_copy
.dw_null:
        mov byte [edi], 0
        inc dword [dmesg_head]
        inc dword [dmesg_count]
        popad
        ret

;---------------------------------------
; SYS_DMESG_WRITE (81): Write a message to the kernel log
; EBX = pointer to null-terminated message string
; Returns: EAX = 0
;---------------------------------------
sys_dmesg_write:
        push esi
        mov esi, ebx
        call dmesg_write_msg
        pop esi
        xor eax, eax
        iretd

;---------------------------------------
; SYS_DMESG_READ (82): Read a kernel log entry
; EBX = entry index (0 = oldest available)
; ECX = destination buffer (DMESG_LINE_SIZE bytes)
; Returns: EAX = 0 on success, -1 if index out of range
;---------------------------------------
sys_dmesg_read:
        pushad
        ; How many valid entries are available?
        mov eax, [dmesg_count]
        test eax, eax
        jz .sdr_fail
        cmp eax, DMESG_ENTRIES
        jle .sdr_have_count
        mov eax, DMESG_ENTRIES
.sdr_have_count:
        ; Index must be < available count
        cmp ebx, eax
        jge .sdr_fail
        ; Compute physical slot:
        ;   oldest_slot = dmesg_head - avail  (mod DMESG_ENTRIES)
        ;   slot = (oldest_slot + index) mod DMESG_ENTRIES
        mov edx, [dmesg_head]
        sub edx, eax            ; edx = dmesg_head - avail
        add edx, ebx            ; edx += requested index
        ; Normalise: add multiple of DMESG_ENTRIES to guarantee positive
        add edx, DMESG_ENTRIES * 4
        ; edx mod DMESG_ENTRIES
        mov eax, edx
        xor edx, edx
        mov edi, DMESG_ENTRIES
        div edi                 ; edx = remainder (slot index)
        imul edx, DMESG_LINE_SIZE
        lea esi, [dmesg_buf + edx]
        ; Destination buffer is in ECX (saved at [esp+24] by pushad)
        mov edi, [esp + 24]
        mov eax, edi
        mov ecx, DMESG_LINE_SIZE
        call user_range_ok
        jc .sdr_fail
        mov ecx, DMESG_LINE_SIZE
        cld
        rep movsb
        mov dword [esp + 28], 0
        popad
        iretd
.sdr_fail:
        mov dword [esp + 28], -1
        popad
        iretd

;---------------------------------------
; SYS_GETARGS (32): Get command-line arguments
; EBX = pointer to destination buffer (max 512 bytes)
; Returns: EAX = length of argument string (0 if none)
;
; A task reads the snapshot taken when it was launched or exec'd. Only the
; legacy no-TCB path (OOM fallback) falls back to the shell's global buffer.
;---------------------------------------
sys_getargs:
        push esi
        push edi
        push dword program_args_buf
        call sched_get_current_task
        test eax, eax
        jz .ga_have_src
        mov eax, [eax + TCB_PID]
        call task_args_slot             ; per-task snapshot, 0 = none
        test eax, eax
        jz .ga_have_src
        mov [esp], eax
.ga_have_src:
        ; Measure the argument string, then validate exactly that range.
        mov esi, [esp]
        xor ecx, ecx
.ga_scan:
        cmp byte [esi + ecx], 0
        je .ga_scanned
        inc ecx
        cmp ecx, 511
        jb .ga_scan
.ga_scanned:
        inc ecx                 ; include NUL
        mov eax, ebx
        call user_range_ok
        jc .ga_bad
        push ecx                ; save length for the return value
        mov esi, [esp+4]
        mov edi, ebx
        cld
        rep movsb
        pop eax
        dec eax                 ; length without NUL
        add esp, 4
        pop edi
        pop esi
        iretd
.ga_bad:
        add esp, 4
        pop edi
        pop esi
        mov eax, -1
        iretd


;---------------------------------------
; SYS_STDIN_READ (34): Copy piped/redirected stdin into user buffer
; EBX = destination buffer pointer
; Returns: EAX = bytes copied (>= 0), or -1 if no stdin available
;---------------------------------------
sys_stdin_read:
        cmp byte [stdin_redir_active], 1
        jne .ssr_no_stdin
        push esi
        push edi
        push ecx
        mov ecx, [stdin_redir_len]
        cmp ecx, 0
        je .ssr_empty
        cmp ecx, BATCH_BUFFER_SIZE - 1
        jbe .ssr_size_ok
        mov ecx, BATCH_BUFFER_SIZE - 1
.ssr_size_ok:
        ; Validate the destination range before copying.
        mov eax, ebx
        call user_range_ok      ; ECX = length
        jc .ssr_bad_pop
        mov esi, redir_in_buf
        mov edi, ebx
        mov eax, ecx            ; save count before rep movsb clobbers ECX
        rep movsb
        mov byte [edi], 0       ; null-terminate
        mov byte [stdin_redir_active], 0
        pop ecx
        pop edi
        pop esi
        iretd
.ssr_empty:
        pop ecx
        pop edi
        pop esi
        xor eax, eax
        iretd
.ssr_no_stdin:
        mov eax, -1
        iretd
.ssr_bad_pop:
        pop ecx
        pop edi
        pop esi
        mov eax, -1
        iretd

;--- Read entire file into buffer ---
; EBX = filename/path, ECX = buffer pointer
; Returns EAX = bytes read (0 if not found)
sys_fread:
        push esi
        push edi
        push edx

        ; Validate the path and the destination before either is touched.
        mov eax, ebx
        call validate_user_ptr
        jc .vfr_bad_ptr
        mov eax, ecx
        call validate_user_ptr
        jc .vfr_bad_ptr

        ; Check which mount the path belongs to
        push ebx
        push ecx
        call vfs_route          ; EAX = mount entry (EBX=path)
        pop  ecx                ; restore dest buf
        pop  ebx                ; restore filename

        test eax, eax
        jz   .vfr_hbfs          ; no mount → fall back
        cmp  byte [eax + VFS_MT_TYPE], VFS_FS_HBFS
        je   .vfr_hbfs          ; HBFS → use fast hbfs_read_file

        ; Non-HBFS: open via VFS, read all, close
        mov  [.vfr_buf], ecx    ; save dest buf
        ; vfs_open(EBX=path, ECX=flags)
        mov  ecx, FD_FLAG_READ
        call vfs_open           ; EAX = vfd or -1
        cmp  eax, -1
        je   .vfr_fail
        mov  ebx, eax           ; EBX = vfd
        mov  ecx, [.vfr_buf]   ; ECX = dest buf
        mov  edx, 65536         ; EDX = max bytes (64 KB)
        call vfs_read           ; EAX = bytes read or -1
        push eax                ; save byte count
        ; EBX still = vfd (vfs_read preserves EBX)
        call vfs_close
        pop  eax
        cmp  eax, -1
        je   .vfr_fail
        pop  edx
        pop  edi
        pop  esi
        iretd

.vfr_hbfs:
        ; The path is split here and the base name read from the directory it
        ; entered, which is the shape every other file syscall uses. Handing the
        ; whole path to hbfs_read_file instead would use that function's own,
        ; older directory save/restore pair: a read that fails half way through
        ; left the shell's current directory inside the file's directory, so the
        ; next call resolved its path from the wrong place.
        mov  [.vfr_dest], ecx           ; ECX = the caller's buffer
        call hbfs_enter_path            ; EBX = path -> path_base_buf
        test eax, eax
        jnz  .vfr_fail
        mov  esi, path_base_buf
        mov  edi, [.vfr_dest]
        call hbfs_read_file             ; ESI=name, EDI=dest -> ECX=size, CF on error
        mov  [.vfr_len], ecx
        pushfd
        call path_leave
        popfd
        jc   .vfr_fail
        mov  eax, [.vfr_len]            ; EAX = bytes read
        pop  edx
        pop  edi
        pop  esi
        iretd

.vfr_bad_ptr:
.vfr_fail:
        pop  edx
        pop  edi
        pop  esi
        xor  eax, eax
        iretd
.vfr_buf:  dd 0
.vfr_dest: dd 0
.vfr_len:  dd 0

;--- Write entire file (create/overwrite) ---
; EBX = filename/path, ECX = buffer pointer, EDX = size
; Returns EAX = 0 on success, -1 on error
sys_fwrite:
        pushad
        ; Validate the source buffer [ECX, ECX+EDX) before any backend reads it.
        push ecx
        push edx
        mov eax, ecx
        mov ecx, edx
        call user_range_ok
        pop edx
        pop ecx
        jc .fwrite_bad
        ; Save parameters
        mov [.fw_name], ebx
        mov [.fw_buf], ecx
        mov [.fw_size], edx
        ; ESI = file type (0 = default to FTYPE_TEXT). A link is a type a
        ; caller may store: `pkg install` registers a program by writing one
        ; into /apps using the registry link type.
        cmp esi, FTYPE_TEXT
        jb .fw_default_type
        cmp esi, FTYPE_LINK
        ja .fw_default_type
        mov [.fw_type], esi
        jmp .fw_type_set
.fw_default_type:
        mov dword [.fw_type], FTYPE_TEXT
.fw_type_set:
        ; Check mount: route /tmp/* through VFS
        call vfs_route          ; EBX=path -> EAX=mount entry
        test eax, eax
        jz   .fwrite_hbfs
        cmp  byte [eax + VFS_MT_TYPE], VFS_FS_HBFS
        je   .fwrite_hbfs

        ; Non-HBFS (tmpfs etc.): truncate-then-write
        ; Unlink first to ensure overwrite semantics (ignore error)
        mov  ebx, [.fw_name]
        call vfs_unlink
        ; Now open for write (creates fresh entry)
        mov  ebx, [.fw_name]
        mov  ecx, FD_FLAG_WRITE
        call vfs_open           ; EAX = vfd or -1
        cmp  eax, -1
        je   .fwrite_err
        mov  ebx, eax           ; vfd
        mov  ecx, [.fw_buf]
        mov  edx, [.fw_size]
        call vfs_write          ; EAX = bytes written or -1
        push eax
        call vfs_close          ; close regardless
        pop  eax
        cmp  eax, -1
        je   .fwrite_err
        mov  dword [esp + 28], 0  ; EAX = 0 in pushad frame
        popad
        iretd

.fwrite_hbfs:
        ; === legacy HBFS path ===
        ; Delete old file if it exists
        mov esi, [.fw_name]
        call hbfs_load_root_dir
        call hbfs_find_file
        jc .fwrite_new
        ; EDI = dir entry pointer from hbfs_find_file. Replacing a file is a
        ; write to it, so the caller is held to its write bit before the old
        ; entry is deleted.
        mov ebx, HBFS_ACC_WRITE
        call hbfs_access_current
        test eax, eax
        jnz .fwrite_denied
        call hbfs_delete_file_entry
        jmp .fwrite_new
.fwrite_denied:
        mov dword [esp + 28], -1
        popad
        iretd
.fwrite_new:
        ; Create new file with specified type. A path is a name plus a place:
        ; split it, enter the directory, and create the final component there,
        ; so "write /docs/x.txt" lands in /docs rather than storing an entry
        ; called "/docs/x.txt" in whatever directory was already current.
        push esi
        push edi
        push ecx
        mov  ebx, [.fw_name]
        call hbfs_enter_path
        pop  ecx
        pop  edi
        pop  esi
        test eax, eax
        jnz  .fwrite_err
        mov esi, path_base_buf  ; filename
        mov edi, [.fw_buf]      ; data buffer
        mov ecx, [.fw_size]     ; size
        mov edx, [.fw_type]
        call hbfs_create_file
        pushfd
        call path_leave
        popfd
        jc .fwrite_err
        mov dword [esp + 28], 0 ; set EAX = 0 in pushad frame
        popad
        iretd
.fwrite_err:
        popad
        mov eax, -1
        iretd
.fwrite_bad:
        ; Invalid user source buffer: do not read it.
        popad
        mov eax, -1
        iretd
.fw_name: dd 0
.fw_buf:  dd 0
.fw_size: dd 0
.fw_type: dd 0

OPEN_O_CREAT    equ 0x0040              ; the POSIX numbers, so a program that
OPEN_O_TRUNC    equ 0x0200              ; includes <fcntl.h> passes them through
OPEN_O_APPEND   equ 0x0400

sys_open_fd:
        ; SYS_OPEN  (5): EBX=path, ECX=O_* flags → EAX=vfd or -1
        ; The fd layer speaks FD_FLAG_* bits, and they do not line up with the
        ; POSIX numbers (O_WRONLY is 1, FD_FLAG_READ is 1), so the mapping
        ; happens here, once, and everything below sees the same convention.
        ;
        ; O_CREAT and O_TRUNC are settled before the descriptor exists: a create
        ; makes the file and a truncate empties it, and the open that follows
        ; then opens what is there. Both used to be left to the caller, and the
        ; only door that made a file was SYS_FWRITE, which understood a bare
        ; name - so open("w") on a path failed and created an entry called
        ; "/a/b.txt" when it did not.
        push ecx                        ; invocation-local O_* flags

        test ecx, OPEN_O_CREAT | OPEN_O_TRUNC
        jz   .sof_map
        push esi
        push edi
        push ebx                        ; the path has to survive the backends
        mov  eax, ebx
        call validate_user_ptr
        jc   .sof_create_bad
        call vfs_route                  ; EBX=path -> EAX = mount entry, or 0
        test eax, eax
        jz   .sof_create_done
        cmp  byte [eax + VFS_MT_TYPE], VFS_FS_HBFS
        jne  .sof_create_mount
        mov  ecx, [esp + 12]
        mov  edx, FTYPE_TEXT
        test ecx, OPEN_O_TRUNC
        jz   .sof_hbfs_create
        call hbfs_truncate_path
        jmp  .sof_create_done
.sof_hbfs_create:
        test ecx, OPEN_O_CREAT
        jz   .sof_create_done
        call hbfs_create_path
        jmp  .sof_create_done
.sof_create_mount:
        ; Every other backend answers unlink, and the write-open below recreates
        ; what it removed (tmpfs). A missing name fails there harmlessly and the
        ; open reports it.
        call vfs_unlink
.sof_create_done:
        pop  ebx
        pop  edi
        pop  esi
        jmp  .sof_map
.sof_create_bad:
        pop  ebx
        pop  edi
        pop  esi
        mov  eax, -1
        add esp, 4                     ; discard saved O_* flags
        iretd

.sof_map:
        mov  ecx, [esp]
        test ecx, 2                     ; O_RDWR
        jnz .sof_map_rw
        test ecx, 1                     ; O_WRONLY
        jnz .sof_map_w
        mov ecx, FD_FLAG_READ           ; O_RDONLY (and 0)
        jmp .sof_mapped
.sof_map_w:
        mov ecx, FD_FLAG_WRITE
        jmp .sof_mapped
.sof_map_rw:
        mov ecx, FD_FLAG_READ | FD_FLAG_WRITE
.sof_mapped:
        push esi
        push edi
        mov eax, ebx
        call validate_user_ptr
        jc .sof_bad
        call vfs_open
        cmp  eax, -1
        je   .sof_done
        mov  ecx, [esp + 8]
        test ecx, OPEN_O_APPEND
        jz   .sof_done
        push eax
        mov  ebx, eax
        xor  ecx, ecx
        mov  edx, 2                     ; SEEK_END
        call vfs_seek
        pop  eax
.sof_done:
        pop edi
        pop esi
        add esp, 4                     ; discard saved O_* flags
        iretd
.sof_bad:
        pop edi
        pop esi
        mov eax, -1
        add esp, 4                     ; discard saved O_* flags
        iretd

sys_read_fd:
        ; SYS_READ  (6): EBX=vfd, ECX=buf, EDX=len → EAX=bytes or -1
        ; The destination comes straight from ring 3 and fd_read ends in
        ; rep movsb, so validate the whole [buf, buf+len) range. Without this
        ; an unprivileged program can write anywhere in the identity map.
        mov eax, ecx
        mov ecx, edx
        call user_range_ok
        jc  .read_bad
        mov ecx, eax            ; ECX = buf again
        push esi
        push edi
        call vfs_read
        pop edi
        pop esi
        iretd
.read_bad:
        mov eax, -1
        iretd

sys_write_fd:
        ; SYS_WRITE (7): EBX=vfd, ECX=buf, EDX=len → EAX=bytes or -1
        ; Validate the source range: without it a program can read arbitrary
        ; kernel memory and exfiltrate it to a file or the network.
        mov eax, ecx
        mov ecx, edx
        call user_range_ok
        jc  .write_bad
        mov ecx, eax            ; ECX = buf again
        push esi
        push edi
        call vfs_write
        pop edi
        pop esi
        iretd
.write_bad:
        mov eax, -1
        iretd

sys_close_fd:
        ; SYS_CLOSE (8): EBX=vfd → EAX=0 or -1
        push ebx
        call vfs_close
        pop ebx
        iretd

sys_seek_fd:
        ; SYS_SEEK  (10): EBX=vfd, ECX=offset, EDX=whence → EAX=new_pos or -1
        push esi
        call vfs_seek
        pop esi
        iretd

;---------------------------------------
; SYS_MKDIR (12): Create a subdirectory by virtual path
; EBX = pointer to directory path
; Returns: EAX = 0 on success, -1 on error
;---------------------------------------
sys_mkdir:
        push esi
        push edi
        mov eax, ebx
        call validate_user_ptr
        jc .smk_bad
        call vfs_mkdir          ; EBX=path -> EAX=0 or -1
        jmp .smk_done
.smk_bad:
        mov eax, -1
.smk_done:
        pop edi
        pop esi
        iretd

;---------------------------------------
; SYS_READDIR (13): Read directory entry
; EBX = buffer for filename, ECX = entry index (0-based)
; Returns: EAX = file type (0=free, -1=end), ECX = file size
;---------------------------------------
sys_readdir:
        push esi
        push edi
        push edx
        push ebp

        ; Validate the filename destination (253 chars + NUL). ECX carries the
        ; entry index, so it must survive the validation: clobbering it made
        ; every readdir return the same out-of-range slot and hang callers.
        mov eax, ebx
        push ecx
        mov ecx, HBFS_MAX_FILENAME + 1
        call user_range_ok
        pop ecx
        jc .srd_bad

        ; -- VFS routing: build CWD path, check if it maps to a non-HBFS mount --
        push ebx                ; save name_buf
        push ecx                ; save entry_index
        mov  edi, path_search_buf
        call build_cwd_path     ; builds path string into [path_search_buf]
        mov  ebx, path_search_buf
        call vfs_route          ; EAX = mount entry ptr (EBX=cwd_path)
        pop  ecx                ; restore entry_index
        pop  ebx                ; restore name_buf

        test eax, eax
        jz   .srd_hbfs_path     ; no mount found? fall back to HBFS
        cmp  byte [eax + VFS_MT_TYPE], VFS_FS_HBFS
        je   .srd_hbfs_path     ; HBFS mount: use legacy path

        ; Non-HBFS backend (proc/dev/tmp): call backend readdir
        ; Convention: EBX=path, ECX=name_buf, EDX=entry_index
        push eax                ; save mount entry
        mov  edx, ecx           ; EDX = entry_index
        mov  ecx, ebx           ; ECX = name_buf
        mov  ebx, path_search_buf  ; EBX = path
        pop  eax
        call [eax + VFS_MT_READDIR]  ; EAX = type or -1
        ; ECX = 0 (size unknown for virtual entries)
        xor  ecx, ecx
        pop  ebp
        pop  edx
        pop  edi
        pop  esi
        iretd

.srd_hbfs_path:
        ; === legacy HBFS path (ECX=entry_index, EBX=name_buf still intact) ===
        call hbfs_load_root_dir
        call hbfs_get_max_entries
        cmp ecx, eax
        jge .srd_end             ; index >= max entries

        ; Point to entry at index ECX
        mov edi, hbfs_dir_buf
        imul edx, ecx, HBFS_DIR_ENTRY_SIZE
        add edi, edx
        mov ebp, edi             ; save entry pointer

        cmp byte [ebp + DIRENT_TYPE], FTYPE_FREE
        je .srd_free
        cmp byte [ebp + DIRENT_TYPE], FTYPE_STREAM
        je .srd_free

        ; Copy filename to user buffer (EBX), capped at HBFS_MAX_FILENAME+1
        mov esi, ebp
        mov edi, ebx
        mov edx, HBFS_MAX_FILENAME
.srd_cpn:
        lodsb
        stosb
        test al, al
        jz .srd_cpn_done
        dec edx
        jnz .srd_cpn
        mov byte [edi], 0       ; Force null-terminate if at limit
.srd_cpn_done:

        ; Return type in EAX and size in ECX
        movzx eax, byte [ebp + DIRENT_TYPE]
        mov ecx, [ebp + DIRENT_SIZE]

        pop ebp
        pop edx
        pop edi
        pop esi
        iretd

.srd_free:
        ; Empty slot - return type 0
        mov byte [ebx], 0
        xor eax, eax
        xor ecx, ecx
        pop ebp
        pop edx
        pop edi
        pop esi
        iretd

.srd_end:
        ; Past end of directory
        mov byte [ebx], 0
        mov eax, -1
        xor ecx, ecx
        pop ebp
        pop edx
        pop edi
        pop esi
        iretd

.srd_bad:
        ; Invalid user name buffer: do not touch it.
        mov eax, -1
        xor ecx, ecx
        pop ebp
        pop edx
        pop edi
        pop esi
        iretd

;=======================================================================
; NEW SHELL COMMANDS
;=======================================================================

;---------------------------------------
; Command: echo - Print text with $VAR expansion
; Flags: -n  no trailing newline
;---------------------------------------

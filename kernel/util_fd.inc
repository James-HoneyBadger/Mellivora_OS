fd_open:
        pushad
        mov [.fd_mode], ecx
        xor ebx, ebx
.find_fd:
        cmp ebx, FD_MAX
        jae .no_fd
        mov eax, ebx
        imul eax, FD_ENTRY_SIZE
        cmp dword [fd_table + eax], FD_FLAG_CLOSED
        je .got_fd
        inc ebx
        jmp .find_fd
.got_fd:
        ; The free slot number and the path both want EBX - hbfs_enter_path
        ; takes the path there - so the slot is parked first. Using EBX for
        ; both made the number handed back to the caller the *address* of the
        ; path string: every field of the descriptor was written to
        ; fd_table + path * 32, outside the table and usually outside RAM, and
        ; every later read or write of that "fd" was refused because the
        ; number was larger than FD_MAX. A file could be opened and never read.
        mov  [.fd_slot], ebx
        push esi
        mov  ebx, esi
        call hbfs_enter_path
        pop  esi
        test eax, eax
        jnz  .no_fd
        mov  esi, path_base_buf
        call hbfs_find_file
        jc   .no_fd_leave

        ; Permissions are enforced here because every open funnels through
        ; this point: the legacy syscall, the VFS backends and the loader.
        ; The stored mode says who may read and write, the caller's effective
        ; uid/gid decides which triplet applies, and root is not held to it.
        ; EDI is the directory entry from the search, and it is preserved
        ; because the descriptor below is filled from it.
        mov ebx, HBFS_ACC_READ
        mov eax, [.fd_mode]
        test eax, FD_FLAG_WRITE
        jz .fd_acc_check
        or ebx, HBFS_ACC_WRITE
.fd_acc_check:
        call hbfs_access_current        ; EDI = entry, EBX = bits
        test eax, eax
        jnz .no_fd_leave                ; the directory was entered: leave it

        mov ebx, [.fd_slot]
        mov eax, ebx
        imul eax, FD_ENTRY_SIZE
        mov ecx, [.fd_mode]
        mov [fd_table + eax], ecx
        mov ecx, [edi + DIRENT_SIZE]
        mov [fd_table + eax + 4], ecx
        mov ecx, [edi + DIRENT_START_BLOCK]
        mov [fd_table + eax + 8], ecx
        mov dword [fd_table + eax + 12], 0
        mov ecx, [edi + DIRENT_BLOCK_COUNT]
        mov [fd_table + eax + 16], ecx
        ; A v4 extent entry's `start` names a run list, not data. Remember that
        ; block so fd_read can map positions through it; 0 means one run.
        mov ecx, 0
        test word [edi + 254], HBFS4_DE_EXTENTS
        jz  .fd_no_extent
        mov ecx, [edi + DIRENT_START_BLOCK]
.fd_no_extent:
        ; A compressed entry has three shapes, not two: no marker (inline),
        ; an extent block, or -1 for chunks. COMP_NONE can never name an extent
        ; block (block 0 is the journal), so the third value costs no field and
        ; keeps the 32-byte descriptor as it is.
        test word [edi + 254], HBFS4_DE_COMPRESSED
        jz  .fd_not_packed
        mov ecx, COMP_NONE
.fd_not_packed:
        mov [fd_table + eax + 28], ecx
        ; Record which directory this file lives in (for fd_close)
        mov ecx, [current_dir_lba]
        mov [fd_table + eax + 20], ecx
        mov ecx, [current_dir_sects]
        mov [fd_table + eax + 24], ecx
        ; Leave the directory the path named, now that the fd holds the entry's
        ; own numbers rather than a pointer into the directory buffer.
        call path_leave
        mov [esp + 28], ebx
        popad
        ret
.no_fd_leave:
        call path_leave
.no_fd:
        popad
        mov eax, -1
        ret
.fd_mode: dd 0
.fd_slot: dd 0

fd_read:
        pushad
        cmp ebx, FD_MAX
        jae .frd_err
        mov eax, ebx
        imul eax, FD_ENTRY_SIZE
        cmp dword [fd_table + eax], FD_FLAG_CLOSED
        je .frd_err
        mov esi, [fd_table + eax + 12]
        mov edi, [fd_table + eax + 4]
        sub edi, esi
        jle .frd_eof
        cmp edx, edi
        jle .frd_ok
        mov edx, edi
.frd_ok:
        ; Read only the block containing current position
        push ecx
        push edx
        push eax
        ; Which logical block is the position in?
        mov esi, [fd_table + eax + 12]  ; current position
        mov ebx, esi
        shr ebx, 12                     ; position / 4096 = logical block
        ; An extent file maps it through the run list; an inline one adds.
        mov ecx, [fd_table + eax + 28]  ; extent block (0 = inline)
        cmp ecx, COMP_NONE
        je  .frd_packed
        test ecx, ecx
        jz  .frd_inline_block
        mov eax, ecx
        call hbfs_map_extent            ; EAX = physical block
        jc  .frd_block_fail
        jmp .frd_block_ready
.frd_inline_block:
        mov eax, [fd_table + eax + 8]   ; start block
        add eax, ebx                    ; + logical block = actual block
.frd_block_ready:
        shl eax, 3              ; * 8 = sector
        add eax, HBFS_DATA_START
        mov ecx, HBFS_SECTORS_PER_BLK   ; read exactly 1 block (8 sectors)
        mov edi, hbfs_block_buf
        call blk_cache_read             ; served from the block cache when warm
        pop eax
        pop edx
        pop ecx
        jc .frd_err
        jmp .frd_have_block
.frd_packed:
        ; A chunked file: decode the chunk holding this logical block, which is
        ; already in EBX, and hand back the block's 4 KiB.
        mov  ecx, [fd_table + eax + 4]  ; file size
        mov  eax, [fd_table + eax + 8]  ; start = chunk table
        mov  edi, hbfs_block_buf
        call comp_read_block
        jc   .frd_block_fail
        pop  eax
        pop  edx
        pop  ecx
        jmp  .frd_have_block

.frd_block_fail:
        pop eax
        pop edx
        pop ecx
        jmp .frd_err
.frd_have_block:
        ; Calculate offset within the block
        mov esi, [fd_table + eax + 12]
        and esi, (HBFS_BLOCK_SIZE - 1)  ; position mod 4096
        ; Clamp bytes to read to not exceed block boundary
        push edx
        mov edi, HBFS_BLOCK_SIZE
        sub edi, esi            ; bytes remaining in this block
        cmp edx, edi
        jle .frd_blk_ok
        mov edx, edi
.frd_blk_ok:
        pop edi                 ; restore original edx into edi temporarily
        ; edx = actual bytes to read (may be clamped)
        add esi, hbfs_block_buf ; offset into read buffer
        mov edi, ecx            ; dest buffer (original ECX)
        push eax
        mov ecx, edx
        rep movsb
        pop eax
        add [fd_table + eax + 12], edx
        mov [esp + 28], edx
        popad
        ret
.frd_eof:
        popad
        xor eax, eax
        ret
.frd_err:
        popad
        mov eax, -1
        ret

fd_write:
        pushad
        cmp ebx, FD_MAX
        jae .fwr_err
        mov eax, ebx
        imul eax, FD_ENTRY_SIZE
        ; Bit test, not equality: a handle opened read-write has both bits and
        ; must still be writable.
        test dword [fd_table + eax], FD_FLAG_WRITE
        jz  .fwr_err
        ; A chunked file's blocks are chunks, not plaintext: writing in place
        ; would scribble into a payload. The whole-file writers (SYS_FWRITE,
        ; copy, write) replace the entry and are unaffected.
        cmp  dword [fd_table + eax + 28], COMP_NONE
        je   .fwr_err

        ; Save fd offset and parameters
        mov [.fw_fdoff], eax
        mov [.fw_src], ecx          ; source buffer
        mov [.fw_count], edx        ; byte count

        ; Check if position is within allocated blocks
        mov esi, [fd_table + eax + 12]  ; current position
        mov ecx, esi
        shr ecx, 12                      ; block index within file
        cmp ecx, [fd_table + eax + 16]  ; block count
        jge .fwr_full

        ; Read the block that contains the current position
        mov eax, [fd_table + eax + 8]   ; start block
        add eax, ecx                     ; + offset = actual block
        mov [.fw_blknum], eax
        shl eax, 3
        add eax, HBFS_DATA_START
        mov ecx, HBFS_SECTORS_PER_BLK
        mov edi, hbfs_block_buf
        call ata_read_sectors
        jc .fwr_ioerr

        ; Calculate offset within block and clamp write size
        mov eax, [.fw_fdoff]
        mov esi, [fd_table + eax + 12]  ; current position
        and esi, (HBFS_BLOCK_SIZE - 1)  ; offset within block
        mov ebx, HBFS_BLOCK_SIZE
        sub ebx, esi                     ; space remaining in block
        mov edx, [.fw_count]
        cmp edx, ebx
        jle .fw_cnt_ok
        mov edx, ebx                     ; clamp to block boundary
.fw_cnt_ok:
        mov [.fw_actual], edx

        ; Copy from user buffer to block buffer at offset
        mov ecx, edx
        mov edi, hbfs_block_buf
        add edi, esi                     ; offset within block
        mov esi, [.fw_src]
        rep movsb

        ; Write block back to disk
        mov eax, [.fw_blknum]
        shl eax, 3
        add eax, HBFS_DATA_START
        mov ecx, HBFS_SECTORS_PER_BLK
        mov esi, hbfs_block_buf
        call blk_cache_write
        jc .fwr_ioerr

        ; Update file position and size
        mov eax, [.fw_fdoff]
        mov edx, [.fw_actual]
        add [fd_table + eax + 12], edx   ; advance position
        mov ecx, [fd_table + eax + 12]
        cmp ecx, [fd_table + eax + 4]
        jle .fw_no_grow
        mov [fd_table + eax + 4], ecx     ; extend file size
        or  dword [fd_table + eax], FD_FLAG_DIRTY
.fw_no_grow:
        mov [esp + 28], edx              ; return bytes written via EAX
        popad
        ret

.fwr_full:
.fwr_ioerr:
        popad
        xor eax, eax                     ; 0 = nothing written
        ret
.fwr_err:
        popad
        mov eax, -1
        ret

.fw_fdoff:  dd 0
.fw_src:    dd 0
.fw_count:  dd 0
.fw_blknum: dd 0
.fw_actual: dd 0

fd_close:
        cmp ebx, FD_MAX
        jae .fcl_bad
        pushad
        mov eax, ebx
        imul eax, FD_ENTRY_SIZE

        ; Only a handle that grew the file itself persists its size into the
        ; directory. A write-opened handle that never called fd_write still
        ; carries the size it saw at open, and an open cannot be assumed to
        ; still describe the entry: SYS_FWRITE replaces the whole entry, so by
        ; close time the descriptor's number is older than the file's. Writing
        ; it back shrank every file stdio had just written to its length at
        ; open - zero for a file created by the same fopen().
        test dword [fd_table + eax], FD_FLAG_DIRTY
        jz   .fcl_mark_closed

        ; Save start_block and file_size from FD entry
        mov ebp, [fd_table + eax + 8]    ; start_block
        mov edx, [fd_table + eax + 4]    ; file_size (possibly grown)

        ; Switch to the directory where this file lives (recorded at open time)
        ; Save current CWD first
        push dword [current_dir_lba]
        push dword [current_dir_sects]
        mov ecx, [fd_table + eax + 20]   ; directory LBA from fd entry
        mov [current_dir_lba], ecx
        mov ecx, [fd_table + eax + 24]   ; directory sector count from fd entry
        mov [current_dir_sects], ecx

        ; Find directory entry by matching start_block
        call hbfs_load_root_dir
        mov edi, hbfs_dir_buf
        push edx                        ; preserve final file size across DIV
        call hbfs_get_max_entries
        pop edx
        mov ecx, eax
.fcl_scan:
        cmp byte [edi + DIRENT_TYPE], FTYPE_FREE
        je .fcl_skip
        cmp [edi + DIRENT_START_BLOCK], ebp
        je .fcl_found
.fcl_skip:
        add edi, HBFS_DIR_ENTRY_SIZE
        loop .fcl_scan
        jmp .fcl_restore_cwd             ; entry not found, just close

.fcl_found:
        ; Update file size and modified timestamp in directory entry
        mov [edi + DIRENT_SIZE], edx
        call rtc_get_timestamp
        mov [edi + DIRENT_MODIFIED], eax
        call hbfs_save_root_dir

.fcl_restore_cwd:
        ; Restore original CWD
        pop dword [current_dir_sects]
        pop dword [current_dir_lba]

.fcl_mark_closed:
        mov eax, ebx
        imul eax, FD_ENTRY_SIZE
        mov dword [fd_table + eax], FD_FLAG_CLOSED
        popad
.fcl_bad:
        ret

fd_seek:
        pushad
        cmp ebx, FD_MAX
        jae .fsk_err
        mov eax, ebx
        imul eax, FD_ENTRY_SIZE
        cmp dword [fd_table + eax], FD_FLAG_CLOSED
        je .fsk_err
        cmp edx, 0
        je .fsk_set
        cmp edx, 1
        je .fsk_cur
        cmp edx, 2
        je .fsk_end
        jmp .fsk_err
.fsk_set:
        mov [fd_table + eax + 12], ecx
        jmp .fsk_done
.fsk_cur:
        add [fd_table + eax + 12], ecx
        jmp .fsk_done
.fsk_end:
        mov edx, [fd_table + eax + 4]
        add edx, ecx
        mov [fd_table + eax + 12], edx
.fsk_done:
        mov edx, [fd_table + eax + 12]
        mov [esp + 28], edx
        popad
        ret
.fsk_err:
        popad
        mov eax, -1
        ret

;=======================================================================
; ENVIRONMENT VARIABLES
;=======================================================================

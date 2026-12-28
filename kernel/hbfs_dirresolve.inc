; Explicit, read-only HBFS directory enumeration. No cwd/cache mutation.
; syscall arguments: EBX=absolute path, ECX=visible ordinal, EDX=name output,
; ESI=destination capacity, EDI=path bytes including NUL. Return type 1..5,
; 0 EOF, negative error. Wire result preserves all other registers.
; Per-call stack owns path and parent extent pairs; a private 32-page buffer
; holds one verified directory at a time. Virtual mounts are not supported.
sys_readdir_path:
        pushad
        mov ebp, esp
        sub esp, 680
        cld
        mov dword [ebp-4], 0       ; private extent pointer
        mov dword [ebp-8], 0       ; depth
        mov dword [ebp-12], HBFS_ROOT_DIR_START
        mov dword [ebp-16], HBFS_ROOT_DIR_SECTS
        mov ecx, [ebp+0]          ; input path length
        cmp ecx, 2
        jb .bad
        cmp ecx, 512
        ja .bad
        mov eax, [ebp+16]
        call user_range_ok
        jc .bad
        mov ecx, [ebp+0]
        mov esi, [ebp+16]
        lea edi, [ebp-680]        ; 512-byte path copy
        rep movsb
        cmp byte [edi-1], 0
        jne .bad
        lea esi, [ebp-680]
        cmp byte [esi], '/'
        jne .bad
        cmp dword [ebp+4], HBFS_MAX_FILENAME+1
        jb .bad
        mov eax, [ebp+20]
        mov ecx, HBFS_MAX_FILENAME+1
        call user_range_ok
        jc .bad
        call hbfs_require_mounted
        jc .bad
        mov edi, hbfs_root_dir_mode_entry
        mov ebx, HBFS_ACC_READ | HBFS_ACC_EXEC
        call hbfs_access_current
        test eax, eax
        jnz .bad
        mov ecx, HBFS_ROOT_DIR_SIZE/4096
        call pmm_alloc_pages
        test eax, eax
        jz .bad
        mov [ebp-4], eax
        lea esi, [ebp-680]
.next:
        cmp byte [esi], '/'
        jne .component
        inc esi
        jmp .next
.component:
        cmp byte [esi], 0
        je .enumerate
        mov [ebp-20], esi         ; component start
        xor ecx,ecx
.len:
        cmp byte [esi+ecx], 0
        je .len_done
        cmp byte [esi+ecx], '/'
        je .len_done
        inc ecx
        cmp ecx, HBFS_MAX_FILENAME
        jbe .len
        jmp .bad
.len_done:
        mov [ebp-24], ecx
        add esi,ecx
        mov [ebp-28],esi         ; next component
        mov esi,[ebp-20]
        cmp ecx,1
        jne .dotdot
        cmp byte [esi],'.'
        je .resume
.dotdot:
        cmp ecx,2
        jne .lookup
        cmp word [esi],0x2e2e
        jne .lookup
        mov ecx,[ebp-8]
        test ecx,ecx
        jz .resume
        dec ecx
        mov [ebp-8],ecx
        lea edi,[ebp-160+ecx*8]
        mov eax,[edi]
        mov [ebp-12],eax
        mov eax,[edi+4]
        mov [ebp-16],eax
        jmp .resume
.lookup:
        ; Do not expose shadowed virtual mounts at root.
        cmp dword [ebp-8],0
        jne .read_parent
        mov esi,[ebp-20]
        mov ecx,[ebp-24]
        mov al,[esi+ecx]
        push eax
        mov byte [esi+ecx],0
        dec esi
        mov ebx,esi
        call vfs_route
        mov edx,eax
        mov esi,[ebp-20]
        mov ecx,[ebp-24]
        pop eax
        mov [esi+ecx],al
        test edx,edx
        jz .bad
        cmp byte [edx+VFS_MT_TYPE],VFS_FS_HBFS
        jne .bad
.read_parent:
        call .read_extent
        jc .bad
        mov edi,[ebp-4]
.find:
        cmp ecx,HBFS_DIR_ENTRY_SIZE
        jb .bad
        cmp byte [edi+HBFS_DE_TYPE],FTYPE_DIR
        jne .skip
        push ecx
        push edi
        mov esi,[ebp-20]
        mov ecx,[ebp-24]
        repe cmpsb
        jne .nomatch
        cmp byte [edi],0
        jne .nomatch
        pop edi
        pop ecx
        mov ebx,HBFS_ACC_READ | HBFS_ACC_EXEC
        call hbfs_access_current
        test eax,eax
        jnz .bad
        mov eax,[edi+DIRENT_START_BLOCK]
        mov edx,[edi+DIRENT_BLOCK_COUNT]
        test edx,edx
        jz .bad
        cmp edx,HBFS_ROOT_DIR_BLOCKS
        ja .bad
        cmp eax,HBFS_JOURNAL_BLOCKS
        jb .bad
        mov ecx,eax
        add ecx,edx
        jc .bad
        cmp ecx,[hbfs_total_blocks]
        ja .bad
        mov ecx,[ebp-8]
        cmp ecx,DIR_STACK_MAX
        jae .bad
        lea esi,[ebp-160+ecx*8]
        mov ebx,[ebp-12]
        mov [esi],ebx
        mov ebx,[ebp-16]
        mov [esi+4],ebx
        inc dword [ebp-8]
        shl eax,3
        add eax,HBFS_DATA_START
        mov [ebp-12],eax
        shl edx,3
        mov [ebp-16],edx
.resume:
        mov esi,[ebp-28]
        jmp .next
.nomatch:
        pop edi
        pop ecx
.skip:
        add edi,HBFS_DIR_ENTRY_SIZE
        sub ecx,HBFS_DIR_ENTRY_SIZE
        jmp .find
.enumerate:
        call .read_extent
        jc .bad
        mov esi,[ebp-4]
        mov edx,[ebp+24]
        mov edi,[ebp+20]
        call hbfs_dirscan_ordinal
        cmp eax,-1
        jne .finish
        xor eax,eax
        jmp .finish
.bad:
        mov eax,-1
.finish:
        mov [ebp+28],eax
        mov eax,[ebp-4]
        test eax,eax
        jz .return
        mov ecx,HBFS_ROOT_DIR_SIZE/4096
        call pmm_free_pages
.return:
        mov esp,ebp
        popad
        iretd
; EAX/ECX/EDX/EBX scratch. ECX returns verified payload bytes.
.read_extent:
        mov eax,[ebp-12]
        mov ecx,[ebp-16]
        mov edi,[ebp-4]
        call ata_read_sectors
        jc .read_bad
        shl ecx,9
        cmp dword [hbfs_super_buf],HBFS4_MAGIC
        jne .read_ok
        mov eax,[ebp-4]
        call hbfs_verify_run
        jc .read_bad
        sub ecx,HBFS4_RUN_CHECKSUM_BYTES
.read_ok:
        clc
        ret
.read_bad:
        stc
        ret

; Scan a CRC-verified directory extent already owned by the kernel.
; ESI=extent, ECX=bytes (<=HBFS_ROOT_DIR_SIZE), EDX=visible ordinal,
; EDI=kernel-owned output buffer (HBFS_MAX_FILENAME+1).
; EAX=FTYPE_* or -1 EOF, -2 malformed; all other registers preserved.
hbfs_dirscan_ordinal:
        push ebx
        push ecx
        push edx
        push esi
        push edi
        mov byte [edi], 0
        cmp ecx, HBFS_ROOT_DIR_SIZE
        ja .malformed
.scan:
        cmp ecx, HBFS_DIR_ENTRY_SIZE
        jb .eof
        movzx eax, byte [esi + HBFS_DE_TYPE]
        cmp al, FTYPE_FREE
        je .skip
        cmp al, FTYPE_STREAM
        je .skip
        cmp al, FTYPE_LINK
        ja .malformed
        test edx, edx
        jz .found
        dec edx
.skip:
        add esi, HBFS_DIR_ENTRY_SIZE
        sub ecx, HBFS_DIR_ENTRY_SIZE
        jmp .scan
.found:
        xor ebx, ebx
        cmp byte [esi], 0
        je .malformed
.validate:
        cmp byte [esi + ebx], 0
        je .copy
        inc ebx
        cmp ebx, HBFS_MAX_FILENAME + 1
        jb .validate
        jmp .malformed
.copy:
        mov ecx, ebx
        inc ecx
        cld
        rep movsb
        jmp .done
.eof:
        mov eax, -1
        jmp .done
.malformed:
        mov eax, -2
.done:
        pop edi
        pop esi
        pop edx
        pop ecx
        pop ebx
        ret

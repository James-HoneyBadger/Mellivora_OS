elf_load_program:
        pushad
        cmp byte [PROGRAM_BASE + 4], 1          ; ELFCLASS32
        jne .elf_bad
        cmp byte [PROGRAM_BASE + 5], 1          ; ELFDATA2LSB
        jne .elf_bad
        cmp word [PROGRAM_BASE + 42], ELF_PHDR_SIZE     ; e_phentsize
        jne .elf_bad

        mov edi, [PROGRAM_BASE + 24]            ; e_entry
        mov [.elf_entry], edi
        mov dword [.elf_max], PROGRAM_BASE

        movzx ecx, word [PROGRAM_BASE + 44]     ; e_phnum
        cmp ecx, ELF_MAX_PHDRS
        ja .elf_bad

        ; The table has to fit inside the window the file was read into. The
        ; offset is checked on its own first: an image is untrusted input, and
        ; an offset near 4 GB would wrap the addition below past the bound.
        mov esi, [PROGRAM_BASE + 28]            ; e_phoff
        cmp esi, PROGRAM_MAX_SIZE
        jae .elf_bad
        mov ebx, ecx
        imul ebx, ELF_PHDR_SIZE                 ; e_phnum * sizeof(Elf32_Phdr)
        add esi, ebx                            ; one past the end of the table
        cmp esi, PROGRAM_MAX_SIZE
        ja .elf_bad

        ; Snapshot the table: the first copy below lands on top of it.
        test ecx, ecx
        jz .elf_ok
        push ecx
        mov esi, [PROGRAM_BASE + 28]
        add esi, PROGRAM_BASE
        mov edi, elf_phdrs
        imul ecx, ELF_PHDR_SIZE
        cld
        rep movsb
        pop ecx

        mov ebx, elf_phdrs
.load_seg:
        cmp ecx, 0
        je .elf_ok
        cmp dword [ebx], ELF_PT_LOAD
        jne .next_ph

        push ecx
        mov esi, PROGRAM_BASE
        add esi, [ebx + 4]                      ; p_offset: the file's copy
        mov edi, [ebx + 8]                      ; p_vaddr: where it runs
        mov edx, [ebx + 16]                     ; p_filesz
        test edx, edx
        jz .zero_bss
        cmp esi, edi
        jne .seg_copy
        add edi, edx                            ; already in place: loaded
        jmp .zero_bss
.seg_copy:
        mov ecx, edx
        cld
        rep movsb                               ; EDI = p_vaddr + p_filesz
.zero_bss:
        mov ecx, [ebx + 20]                     ; p_memsz - p_filesz
        sub ecx, [ebx + 16]
        jle .seg_ok
        xor al, al
        cld
        rep stosb
.seg_ok:
        ; Track the end of the last loaded segment so the heap starts there.
        mov eax, [ebx + 8]
        add eax, [ebx + 20]
        cmp eax, [.elf_max]
        jbe .seg_max_ok
        mov [.elf_max], eax
.seg_max_ok:
        pop ecx

.next_ph:
        add ebx, ELF_PHDR_SIZE
        dec ecx
        jmp .load_seg

.elf_ok:
        mov eax, [.elf_max]
        mov [esp + 20], eax             ; out: EDX = first free byte
        mov eax, [.elf_entry]
        mov [esp + 28], eax
        popad
        clc
        ret

.elf_bad:
        popad
        stc
        ret

.elf_entry: dd 0
.elf_max:   dd 0
elf_phdrs:  times (ELF_MAX_PHDRS * ELF_PHDR_SIZE) db 0

;=======================================================================
; FILE DESCRIPTOR TABLE
;=======================================================================

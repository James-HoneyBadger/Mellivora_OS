speaker_beep:
        pushad
        mov eax, PIT_FREQ
        xor edx, edx
        div ebx
        push eax
        mov al, 0xB6
        out PIT_CMD, al
        pop eax
        out PIT_CH2, al
        mov al, ah
        out PIT_CH2, al
        in al, SPEAKER_PORT
        or al, 0x03
        out SPEAKER_PORT, al
        mov eax, [tick_count]
        add ecx, eax
.bwait: hlt
        cmp [tick_count], ecx
        jl .bwait
        call speaker_off
        popad
        ret

speaker_off:
        push eax
        push edx
        in al, SPEAKER_PORT
        and al, 0xFC
        out SPEAKER_PORT, al
        pop edx
        pop eax
        ret

;=======================================================================
; TSS (Task State Segment) for Ring 3
;=======================================================================

tss_init:
        pushad
        mov edi, tss_struct
        mov ecx, 104 / 4
        xor eax, eax
        rep stosd
        mov dword [tss_struct + 4], KERNEL_STACK
        mov dword [tss_struct + 8], 0x10
        mov word [tss_struct + 102], 104

        sub esp, 8
        sgdt [esp]
        mov ebx, [esp + 2]
        add esp, 8
        add ebx, TSS_SEL
        mov eax, tss_struct
        mov [ebx + 2], ax
        shr eax, 16
        mov [ebx + 4], al
        mov [ebx + 7], ah

        mov ax, TSS_SEL
        ltr ax
        popad
        ret

;=======================================================================
; ELF32 LOADER
;
; Development images only (docs/spec/EXEC.md section 1), kept so the host
; toolchain's output keeps running. Segments are linked at their absolute
; addresses, so this loader cannot move an image.
;
;   In : the file at PROGRAM_BASE
;   Out: EAX = entry point, EDX = first free byte after the image
;        CF set when the header is not a 32-bit little-endian ELF image this
;        loader can place
;
; The program header table is snapshotted before a single byte is copied, and
; it has to be. A normally linked image puts the table at file offset 52 and
; its first PT_LOAD at file offset 0x1000 with address 0x00500000, so the copy
; that places the text lands on top of the table - walking it in place would
; read whatever the copy had just written over it. The snapshot is a fixed
; table of ELF_MAX_PHDRS headers in the kernel image, and an image with more
; than that is refused rather than half-loaded.
;
; Segments are copied in table order. That is safe because a linker never puts
; a segment's file offset below the address it runs at (dest <= src), so no
; copy overwrites a source a later one still has to read.
;=======================================================================

ELF_MAX_PHDRS   equ 16

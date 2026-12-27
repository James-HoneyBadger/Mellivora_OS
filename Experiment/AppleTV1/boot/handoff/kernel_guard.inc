; SPDX-License-Identifier: GPL-3.0-only
; Opt-in entry gate inside the actual Mellivora kernel binary.
; The loader requires the entry signature. Never fall through into the
; normal PC hardware path: first prove the native kernel was reached.
        jmp short atv1_guard_entry
%ifdef ATV1_RESIDENT_G3
        db 'MVATV1G3'
%else
        db 'MVATV1G2'
%endif
atv1_guard_entry:
        cli
        cld
        cmp eax, 0x31565441
        jne atv1_guard_stop
        cmp esi, BOOTINFO_BASE
        jne atv1_guard_stop
        cmp esp, KERNEL_STACK
        jne atv1_guard_stop
        mov ax, cs
        cmp ax, 0x08
        jne atv1_guard_stop
        mov ax, ds
        cmp ax, 0x10
        jne atv1_guard_stop
        mov eax, cr0
        and eax, 0x80000001
        cmp eax, 1
        jne atv1_guard_stop

        cmp dword [esi + 0x2C], 0x31565441
        jne atv1_guard_stop
        cmp dword [esi + 0x00], 0
        jne atv1_guard_stop
        cmp dword [esi + 0x0C], 1
        jne atv1_guard_stop
%ifdef ATV1_RESIDENT_G3
        cmp dword [esi + 0x10], 0x04700000
%else
        cmp dword [esi + 0x10], 0x00800000
%endif
        jne atv1_guard_stop
        cmp dword [esi + 0x14], 12
        jb atv1_guard_stop
        cmp dword [esi + 0x14], 0x00C00000
        ja atv1_guard_stop
        mov eax, [esi + 0x18]
%ifdef ATV1_RESIDENT_G3
        cmp eax, 0x05300000
%else
        cmp eax, 0x01400000
%endif
        jb atv1_guard_stop
        cmp eax, 0x0E000000
        ja atv1_guard_stop
        test eax, 0xFFF
        jnz atv1_guard_stop
        cmp dword [esi + 0x1C], 65536
        jne atv1_guard_stop
        cmp dword [esi + 0x20], 10
        jb atv1_guard_stop
        cmp dword [esi + 0x20], 0x00400000
        ja atv1_guard_stop
        cmp dword [esi + 0x24], 0
        jne atv1_guard_stop
        cmp dword [esi + 0x28], 0x5241564D
        jne atv1_guard_stop
%ifdef ATV1_RESIDENT_G3
        cmp dword [0x04700000], 0x5241564D
%else
        cmp dword [0x00800000], 0x5241564D
%endif
        jne atv1_guard_stop

        ; E820 table must reside inside the separately reserved scratch area.
        mov eax, [esi + 0x48]
%ifdef ATV1_RESIDENT_G3
        cmp eax, 0x07300000
%else
        cmp eax, 0x03400000
%endif
        jb atv1_guard_stop
        test eax, 0xFFF
        jnz atv1_guard_stop
        mov ebx, [esi + 0x4C]
        cmp ebx, 0x10000
        jb atv1_guard_stop
        test ebx, 0xFFF
        jnz atv1_guard_stop
        add ebx, eax
        jc atv1_guard_stop
        cmp ebx, 0x10000000
        ja atv1_guard_stop
        ; Reject overlap between the validated 32 MiB root and scratch.
        mov edx, [esi + 0x18]
        cmp edx, ebx
        jae .root_disjoint
        add edx, 0x02000000
        cmp edx, eax
        ja atv1_guard_stop
.root_disjoint:
        add eax, 0x1000
        cmp [esi + 0x08], eax
        jne atv1_guard_stop
        mov ecx, [esi + 0x04]
        test ecx, ecx
        jz atv1_guard_stop
        cmp ecx, 384
        ja atv1_guard_stop
        ; The loader's complete E820 map must reserve the entire root in
        ; one type-2 interval, and no available interval may overlap it.
        ; The map is bounded within scratch's first 64 KiB.
        mov edi, eax
        mov edx, [esi + 0x18]
        lea ebp, [edx + 0x02000000]
        xor ebx, ebx
.root_map:
        cmp dword [edi + 4], 0
        jne atv1_guard_stop
        cmp dword [edi + 12], 0
        jne atv1_guard_stop
        mov eax, [edi]
        add eax, [edi + 8]
        jc atv1_guard_stop
        cmp eax, edx
        jbe .root_next
        cmp [edi], ebp
        jae .root_next
        cmp dword [edi + 16], 2
        jne atv1_guard_stop
        cmp [edi], edx
        ja .root_next
        cmp eax, ebp
        jb .root_next
        mov ebx, 1
.root_next:
        add edi, 24
        loop .root_map
        test ebx, ebx
        jz atv1_guard_stop

        ; Match the boot console's bounded 32-bit aperture assumptions.
        cmp dword [esi + 0x40], 32
        jne atv1_guard_stop
        mov edi, [esi + 0x30]
        cmp edi, 0x10000000
        jb atv1_guard_stop
        test edi, 3
        jnz atv1_guard_stop
        mov ebx, [esi + 0x34]
        test ebx, 3
        jnz atv1_guard_stop
        cmp ebx, 65536
        ja atv1_guard_stop
        mov ecx, [esi + 0x38]
        cmp ecx, 12
        jb atv1_guard_stop
        cmp ecx, 4096
        ja atv1_guard_stop
        lea eax, [ecx * 4]
        cmp ebx, eax
        jb atv1_guard_stop
        mov eax, [esi + 0x3C]
        cmp eax, 16
        jb atv1_guard_stop
        cmp eax, 2160
        ja atv1_guard_stop
        mul ebx
        test edx, edx
        jnz atv1_guard_stop
        cmp eax, 0x02000000
        ja atv1_guard_stop
        add eax, edi
        jc atv1_guard_stop

%ifdef ATV1_RESIDENT_G3
        ; Resident input callback must point into the retained loader.
        mov eax, [esi + 0x90]
        cmp eax, 0x00101000
        jb atv1_guard_stop
        cmp eax, [esi + 0x94]
        jae atv1_guard_stop
        cmp dword [esi + 0x94], 0x04000000
        ja atv1_guard_stop
%endif
        ; Green stripe in the upper margin confirms execution of kernel code.
        ; No hardware register, filesystem, disk or firmware calls.
        cmp dword [esi + 0x44], 0
        jne atv1_guard_stop
        mov dword [esi + 0x44], 0x4B4F3156
        mov ebp, 8
        mov edx, [esi + 0x38]
        shl edx, 2
        sub ebx, edx
atv1_guard_row:
        mov ecx, [esi + 0x38]
        mov eax, 0x0000A000
        rep stosd
        add edi, ebx
        dec ebp
        jnz atv1_guard_row
%ifdef ATV1_CONTROLLED_INIT
        jmp atv1_controlled_entry
%endif
atv1_guard_stop:
        cli
        hlt
        jmp atv1_guard_stop

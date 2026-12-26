; SPDX-License-Identifier: GPL-3.0-only
; Original implementation using documented Apple IR five-byte HID reports.
; Event IDs: 1 menu, 2 play, 3 right, 4 left, 5 up, 6 down, 7 select.
; ESI bytes, ECX actual report length, EDX monotonic ms -> EAX event or zero.
; A remote ID is selected on the first valid full press (volatile only).
atv1_ir_reset:
        pushad
        xor eax, eax
        mov edi, atv1_ir_state
        mov ecx, (atv1_ir_state_end - atv1_ir_state) / 4
        rep stosd
        popad
        ret

atv1_ir_decode:
        push ebx
        push ecx
        push esi
        push edi
        xor eax, eax
        cmp ecx, 5
        jne .out
        cmp byte [esi], 0x26
        je .repeat
        cmp byte [esi], 0x25
        jne .out
        cmp word [esi + 1], 0xEE87
        jne .out
        movzx ebx, byte [esi + 3]
        cmp dword [atv1_ir_bound], 0
        je .key
        cmp ebx, [atv1_ir_id]
        jne .out
.key:
        movzx ecx, byte [esi + 4]
        and ecx, 0xFE                   ; odd/even variants
        cmp ecx, 0x5C
        je .prefix
        cmp ecx, 0x5E
        je .prefix
        cmp ecx, 2
        jb .clear_pending
        cmp ecx, 12
        ja .clear_pending
        shr ecx, 1
        cmp ecx, 2
        jne .press
        cmp dword [atv1_ir_pending], 0
        je .press
        cmp ebx, [atv1_ir_pending_id]
        jne .press
        mov edi, edx
        sub edi, [atv1_ir_pending_ms]
        cmp edi, 250
        ja .press
        mov ecx, [atv1_ir_pending]
.press:
        mov dword [atv1_ir_pending], 0
        mov dword [atv1_ir_bound], 1
        mov [atv1_ir_id], ebx
        mov [atv1_ir_last], ecx
        mov [atv1_ir_seen], edx
        mov [atv1_ir_emitted], edx
        mov eax, ecx
        jmp .out
.prefix:
        mov dword [atv1_ir_pending], 2
        cmp ecx, 0x5E
        je .prefix_save
        mov dword [atv1_ir_pending], 7
.prefix_save:
        mov [atv1_ir_pending_id], ebx
        mov [atv1_ir_pending_ms], edx
        jmp .out
.clear_pending:
        mov dword [atv1_ir_pending], 0
        jmp .out
.repeat:
        cmp dword [atv1_ir_bound], 1
        jne .out
        cmp dword [esi + 1], 0
        je .repeat_time
        cmp word [esi + 1], 0xEE87
        jne .out
        movzx ebx, byte [esi + 3]
        cmp ebx, [atv1_ir_id]
        jne .out
        movzx ecx, byte [esi + 4]
        and ecx, 0xFE
        shr ecx, 1
        cmp ecx, [atv1_ir_last]
        jne .out
.repeat_time:
        mov ecx, edx
        sub ecx, [atv1_ir_seen]
        cmp ecx, 180
        ja .out
        mov [atv1_ir_seen], edx
        mov ecx, [atv1_ir_last]
        cmp ecx, 3
        jb .out                         ; never auto-repeat MENU/PLAY/SELECT
        cmp ecx, 6
        ja .out
        mov edi, edx
        sub edi, [atv1_ir_emitted]
        cmp edi, 100
        jb .out
        mov [atv1_ir_emitted], edx
        mov eax, ecx
.out:
        pop edi
        pop esi
        pop ecx
        pop ebx
        ret

; Test the actual kernel decoder, not a reimplementation.
; Each fixture: 5 bytes, actual length, expected event, timestamp.
atv1_ir_selftest:
        push ebx
        push ecx
        push edx
        push esi
        call atv1_ir_reset
        mov esi, .cases
        mov ebx, (.end - .cases) / 11
.next:
        movzx ecx, byte [esi + 5]
        mov edx, [esi + 7]
        call atv1_ir_decode
        cmp al, [esi + 6]
        jne .fail
        add esi, 11
        dec ebx
        jnz .next
        xor eax, eax
        jmp .done
.fail:
        mov eax, ebx
.done:
        pop esi
        pop edx
        pop ecx
        pop ebx
        ret
.cases:
        db 0x26,0,0,0,0,5,0
        dd 0
        db 0x25,0x87,0xEE,0x83,0x03,4,0
        dd 1
        db 0x25,0x87,0xEE,0x83,0x03,5,1
        dd 10
        db 0x26,0,0,0,0,5,0
        dd 120
        db 0x25,0x87,0xEE,0x83,0x0A,5,5
        dd 200
        db 0x26,0,0,0,0,5,0
        dd 250
        db 0x26,0,0,0,0,5,5
        dd 305
        db 0x26,0x87,0xEE,0x83,0x0B,5,5
        dd 410
        db 0x26,0x87,0xEE,0x81,0x0B,5,0
        dd 520
        db 0x26,0,0,0,0,5,0
        dd 800
        db 0x25,0x87,0xE0,0x83,0x06,5,0
        dd 810
        db 0x25,0x87,0xEE,0x82,0x04,5,0
        dd 820
        db 0x25,0x87,0xEE,0x83,0x5C,5,0
        dd 830
        db 0x25,0x87,0xEE,0x83,0x05,5,7
        dd 840
        db 0x25,0x87,0xEE,0x83,0x5F,5,0
        dd 850
        db 0x25,0x87,0xEE,0x83,0x04,5,2
        dd 1110
        db 0x25,0x87,0xEE,0x83,0x07,5,3
        dd 1200
        db 0x25,0x87,0xEE,0x83,0x08,5,4
        dd 1300
        db 0x25,0x87,0xEE,0x83,0x0D,5,6
        dd 1400
.end:

align 4
atv1_ir_state:
atv1_ir_bound: dd 0
atv1_ir_id: dd 0
atv1_ir_last: dd 0
atv1_ir_seen: dd 0
atv1_ir_emitted: dd 0
atv1_ir_pending: dd 0
atv1_ir_pending_id: dd 0
atv1_ir_pending_ms: dd 0
atv1_ir_state_end:

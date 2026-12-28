serial_init:
        pushad

        ; Probe: write scratch register, read back to detect hardware
        mov dx, COM1_PORT + 7   ; Scratch register
        mov al, 0xAE
        out dx, al
        in al, dx
        cmp al, 0xAE
        jne .no_serial

        mov dx, COM1_PORT + 1   ; IER - disable interrupts
        xor al, al
        out dx, al
        mov dx, COM1_PORT + 3   ; LCR - enable DLAB
        mov al, 0x80
        out dx, al
        mov dx, COM1_PORT       ; Divisor low (1 = 115200 baud)
        mov al, 1
        out dx, al
        mov dx, COM1_PORT + 1   ; Divisor high
        xor al, al
        out dx, al
        mov dx, COM1_PORT + 3   ; 8N1
        mov al, 0x03
        out dx, al
        mov dx, COM1_PORT + 2   ; Enable FIFO, clear, 14-byte threshold
        mov al, 0xC7
        out dx, al
        mov dx, COM1_PORT + 4   ; RTS/DTR
        mov al, 0x03
        out dx, al
        mov byte [serial_present], 1
        popad
        ret

.no_serial:
        mov byte [serial_present], 0
        popad
        ret

; Write one character to COM1
; AL = character to send
; No-op if serial not present
serial_putchar:
        cmp byte [serial_present], 0
        je .skip
        push edx
        push eax
        mov ah, al
.wait:  mov dx, COM1_LSR
        in al, dx
        test al, 0x20           ; Transmit Holding Register Empty
        jz .wait
        mov al, ah
        mov dx, COM1_PORT
        out dx, al
        pop eax
        pop edx
.skip:  ret

; Write null-terminated string to COM1
; ESI = string pointer
serial_print:
        pushad
.loop:  lodsb
        or al, al
        jz .done
        call serial_putchar
        jmp .loop
.done:  popad
        ret

; Write 32-bit value in EAX as 8 hex digits to COM1
serial_print_hex:
        pushad
        mov ecx, 8          ; 8 hex digits
        rol eax, 4
.sph_loop:
        push eax
        and al, 0x0F
        cmp al, 0x0A
        jl .sph_digit
        add al, 'A' - 10
        jmp .sph_out
.sph_digit:
        add al, '0'
.sph_out:
        call serial_putchar
        pop eax
        rol eax, 4
        dec ecx
        jnz .sph_loop
        mov al, ' '
        call serial_putchar
        popad
        ret

; Write EAX as unsigned decimal to COM1 (no trailing space)
serial_print_dec:
        pushad
        sub  esp, 16            ; digit buffer, filled backwards
        mov  ebx, 10
        xor  ecx, ecx
.spd_div:
        xor  edx, edx
        div  ebx
        add  dl, '0'
        mov  [esp + ecx], dl
        inc  ecx
        test eax, eax
        jnz  .spd_div
.spd_out:
        dec  ecx
        mov  al, [esp + ecx]
        call serial_putchar
        test ecx, ecx
        jnz  .spd_out
        add  esp, 16
        popad
        ret

; Echo one byte typed on the serial console, so a remote terminal sees the
; line it is typing. AL = the byte; every register is preserved.
serial_echo_input:
        pushad
        mov bl, al
        cmp bl, 0x0D
        je .sei_cr
        cmp bl, 0x08
        je .sei_bs
        cmp bl, 0x20
        jb .sei_done
        cmp bl, 0x7E
        ja .sei_done
        mov al, bl
        call serial_putchar
        jmp .sei_done
.sei_cr:
        mov al, 0x0D
        call serial_putchar
        mov al, 0x0A
        call serial_putchar
        jmp .sei_done
.sei_bs:
        mov al, 0x08
        call serial_putchar
        mov al, ' '
        call serial_putchar
        mov al, 0x08
        call serial_putchar
.sei_done:
        popad
        ret

; Non-blocking read one character from COM1
; Returns: AL = character if available, or 0xFF (-1 unsigned) if none
; Preserves all registers except EAX
serial_getchar:
        cmp byte [serial_present], 0
        je .none
        push edx
        mov dx, COM1_LSR
        in al, dx
        test al, 0x01           ; Data Ready bit
        jz .no_data
        mov dx, COM1_PORT
        in al, dx
        pop edx
        ret
.no_data:
        pop edx
.none:  mov al, 0xFF
        ret

;=======================================================================
; RTC (Real-Time Clock) via CMOS
;=======================================================================

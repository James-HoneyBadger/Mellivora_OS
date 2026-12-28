rtc_read_reg:
        out RTC_INDEX, al
        jmp short $+2
        in al, RTC_DATA
        ret

rtc_bcd_to_bin:
        push ecx
        mov cl, al
        shr al, 4
        mov ah, 10
        mul ah              ; AX = high_nibble * 10
        and cl, 0x0F
        add al, cl
        xor ah, ah
        pop ecx
        ret

rtc_read_time:
        pushad
.wait:  mov al, 0x0A
        call rtc_read_reg
        test al, 0x80
        jnz .wait
        mov al, 0x00
        call rtc_read_reg
        call rtc_bcd_to_bin
        mov [rtc_sec], al
        mov al, 0x02
        call rtc_read_reg
        call rtc_bcd_to_bin
        mov [rtc_min], al
        mov al, 0x04
        call rtc_read_reg
        call rtc_bcd_to_bin
        mov [rtc_hour], al
        mov al, 0x07
        call rtc_read_reg
        call rtc_bcd_to_bin
        mov [rtc_day], al
        mov al, 0x08
        call rtc_read_reg
        call rtc_bcd_to_bin
        mov [rtc_month], al
        mov al, 0x09
        call rtc_read_reg
        call rtc_bcd_to_bin
        mov [rtc_year], al
        mov al, 0x32
        call rtc_read_reg
        cmp al, 0
        je .def_century
        call rtc_bcd_to_bin
        mov [rtc_century], al
        jmp .rtc_done
.def_century:
        mov byte [rtc_century], 20
.rtc_done:
        popad
        ret

;---------------------------------------
; rtc_get_timestamp - Pack current RTC into 32-bit DOS-style timestamp
; Returns: EAX = packed timestamp
;   Bits 31-25: Year (0-127, +2000)
;   Bits 24-21: Month (1-12)
;   Bits 20-16: Day (1-31)
;   Bits 15-11: Hour (0-23)
;   Bits 10-5:  Minute (0-59)
;   Bits 4-0:   Second/2 (0-29)
;---------------------------------------
rtc_get_timestamp:
        push ecx
        call rtc_read_time
        xor eax, eax
        ; Year: century*100 + year - 2000
        movzx ecx, byte [rtc_century]
        imul ecx, 100
        movzx eax, byte [rtc_year]
        add eax, ecx
        sub eax, 2000
        and eax, 0x7F          ; 7 bits
        shl eax, 4
        movzx ecx, byte [rtc_month]
        or eax, ecx            ; 4 bits month
        shl eax, 5
        movzx ecx, byte [rtc_day]
        or eax, ecx            ; 5 bits day
        shl eax, 5
        movzx ecx, byte [rtc_hour]
        or eax, ecx            ; 5 bits hour
        shl eax, 6
        movzx ecx, byte [rtc_min]
        or eax, ecx            ; 6 bits minute
        shl eax, 5
        movzx ecx, byte [rtc_sec]
        shr ecx, 1             ; seconds / 2
        or eax, ecx            ; 5 bits second/2
        pop ecx
        ret

;---------------------------------------
; rtc_get_epoch - Current UTC time as Unix seconds
;   Out: EAX = seconds since 1970-01-01 00:00:00
;   Preserves all other registers.
;---------------------------------------
rtc_get_epoch:
        pushad
        call rtc_read_time

        ; EBP = full year (century*100 + year)
        movzx eax, byte [rtc_century]
        imul eax, 100
        movzx ebx, byte [rtc_year]
        add eax, ebx
        mov ebp, eax

        ; EDI = (year - 1970) * 365 + leap days since 1970
        mov eax, ebp
        sub eax, 1970
        imul eax, 365
        mov edi, eax

        ; leaps(year) = (y-1)/4 - (y-1)/100 + (y-1)/400
        mov eax, ebp
        dec eax
        xor edx, edx
        mov ecx, 4
        div ecx
        mov esi, eax
        mov eax, ebp
        dec eax
        xor edx, edx
        mov ecx, 100
        div ecx
        sub esi, eax
        mov eax, ebp
        dec eax
        xor edx, edx
        mov ecx, 400
        div ecx
        add esi, eax
        sub esi, 477                    ; leaps(1969) = 492 - 19 + 4
        add edi, esi                    ; days to January 1 of this year

        ; Add days before this month (non-leap table), then the leap day.
        movzx ecx, byte [rtc_month]
        cmp ecx, 1
        jae .rge_month_ok
        mov ecx, 1
.rge_month_ok:
        cmp ecx, 12
        jbe .rge_month_clamped
        mov ecx, 12
.rge_month_clamped:
        dec ecx
        movzx esi, word [rge_month_days + ecx*2]
        add edi, esi

        cmp ecx, 2                      ; March or later?
        jl .rge_add_day
        mov eax, ebp
        xor edx, edx
        mov esi, 4
        div esi
        test edx, edx
        jnz .rge_add_day
        mov eax, ebp
        xor edx, edx
        mov esi, 100
        div esi
        test edx, edx
        jnz .rge_leap
        mov eax, ebp
        xor edx, edx
        mov esi, 400
        div esi
        test edx, edx
        jnz .rge_add_day
.rge_leap:
        inc edi

.rge_add_day:
        movzx esi, byte [rtc_day]
        test esi, esi
        jz .rge_seconds
        dec esi
        add edi, esi

.rge_seconds:
        ; seconds = days*86400 + hh*3600 + mm*60 + ss
        mov eax, edi
        mov ecx, 86400
        mul ecx
        mov edi, eax
        movzx eax, byte [rtc_hour]
        imul eax, 3600
        add edi, eax
        movzx eax, byte [rtc_min]
        imul eax, 60
        add edi, eax
        movzx eax, byte [rtc_sec]
        add edi, eax
        mov [esp + 28], edi              ; EAX slot in the pushad frame
        popad
        ret

rge_month_days:
        dw 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334

;---------------------------------------
; rtc_write_reg - Write value to RTC register
; AL = register, AH = value
;---------------------------------------
rtc_write_reg:
        out RTC_INDEX, al
        jmp short $+2
        mov al, ah
        out RTC_DATA, al
        ret

;---------------------------------------
; rtc_bin_to_bcd - Convert binary to BCD
; AL = binary value -> AL = BCD
;---------------------------------------
rtc_bin_to_bcd:
        push ecx
        push edx
        movzx eax, al
        xor edx, edx
        mov ecx, 10
        div ecx             ; AL = tens, DL = ones
        shl al, 4
        or al, dl
        pop edx
        pop ecx
        ret

;---------------------------------------
; rtc_write_time - Write rtc_* fields to CMOS RTC
; Reads from rtc_sec, rtc_min, rtc_hour, rtc_day, rtc_month, rtc_year, rtc_century
;---------------------------------------
rtc_write_time:
        pushad
        ; Disable NMI and wait for update-in-progress to clear
.wt_wait:
        mov al, 0x0A
        call rtc_read_reg
        test al, 0x80
        jnz .wt_wait

        ; Read register B to check BCD/binary mode
        mov al, 0x0B
        call rtc_read_reg
        push eax                ; save reg B

        ; Set bit 7 of register B to inhibit updates during write
        or al, 0x80
        mov ah, al
        mov al, 0x0B
        call rtc_write_reg

        ; Write seconds
        mov al, [rtc_sec]
        call rtc_bin_to_bcd
        mov ah, al
        mov al, 0x00
        call rtc_write_reg

        ; Write minutes
        mov al, [rtc_min]
        call rtc_bin_to_bcd
        mov ah, al
        mov al, 0x02
        call rtc_write_reg

        ; Write hours
        mov al, [rtc_hour]
        call rtc_bin_to_bcd
        mov ah, al
        mov al, 0x04
        call rtc_write_reg

        ; Write day of month
        mov al, [rtc_day]
        call rtc_bin_to_bcd
        mov ah, al
        mov al, 0x07
        call rtc_write_reg

        ; Write month
        mov al, [rtc_month]
        call rtc_bin_to_bcd
        mov ah, al
        mov al, 0x08
        call rtc_write_reg

        ; Write year (2-digit)
        mov al, [rtc_year]
        call rtc_bin_to_bcd
        mov ah, al
        mov al, 0x09
        call rtc_write_reg

        ; Write century
        mov al, [rtc_century]
        call rtc_bin_to_bcd
        mov ah, al
        mov al, 0x32
        call rtc_write_reg

        ; Restore register B (clears inhibit bit)
        pop eax
        mov ah, al
        mov al, 0x0B
        call rtc_write_reg

        popad
        ret

;=======================================================================
; PC SPEAKER
;=======================================================================

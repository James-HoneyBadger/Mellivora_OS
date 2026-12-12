; Legacy BIOS USB-HDD bootstrap. Stage 2 occupies LBAs 1..128.
BITS 16
ORG 0x7c00
        jmp 0:start
start:
        cli
        xor ax, ax
        mov ds, ax
        mov es, ax
        mov ss, ax
        mov sp, 0x7000
        sti
        cld
        mov [drive], dl
        ; Require EDD/LBA extensions and 512-byte logical sectors.
        mov bx, 0x55aa
        mov ah, 0x41
        int 0x13
        jc fail
        cmp bx, 0xaa55
        jne fail
        test cx, 1
        jz fail
        call read64
        jc fail
        mov word [dap_count], 64
        mov word [dap_seg], 0x1800
        mov dword [dap_lba], 65
        call read64
        jc fail
        mov dl, [drive]
        jmp 0x1000:0
; Retry failed or short EDD reads without changing the requested LBA.
read64:
        mov byte [retries], 3
.retry:
        mov word [dap_count], 64
        push ds
        push es
        mov dl, [drive]
        mov si, dap
        mov ah, 0x42
        int 0x13
        pop es
        pop ds
        jc .error
        cmp word [dap_count], 64
        je .ok
.error:
        dec byte [retries]
        jz .failed
        push ds
        push es
        mov dl, [drive]
        xor ah, ah
        int 0x13
        pop es
        pop ds
        jmp .retry
.failed:
        stc
        ret
.ok:
        clc
        ret
fail:
        mov si, message
.print:
        lodsb
        test al, al
        jz .halt
        mov ah, 0x0e
        mov bx, 7
        int 0x10
        jmp .print
.halt:
        cli
        hlt
        jmp .halt
message: db 'Mellivora USB boot failed (BIOS EDD required).',0
drive: db 0
retries: db 0
align 4
dap: db 0x10,0
dap_count: dw 64
           dw 0
dap_seg: dw 0x1000
dap_lba: dq 1
; Raw boot medium; no mounted partition is needed by the loader.
times 510-($-$$) db 0
dw 0xaa55

;=======================================================================
; liveboot.asm - live optical boot loader
;
; Loaded at 0x1000:0000 by install/boot/stage1.asm (the unchanged El Torito
; stub). It finds /KERNEL.BIN and /LIVE.ARC in the ISO9660 tree on the CD,
; loads the kernel to 0x100000 and the archive into a reserved RAM region,
; reserves the RAM root region in the E820 map so the kernel's page allocator
; never hands it out, writes the boot-info block at 0x500, and enters 32-bit
; protected mode with the same GDT stage2 uses.
;
; Memory layout (512 MB machine; works for any machine with >= 64 MB):
;   0x100000  kernel.bin (up to 4 MB)
;   0x800000  LIVE.ARC  (up to 12 MB, reserved)
;   0x1400000 RAM root  (32 MB = 65536 sectors, reserved)
;
; No hard disk is read or written. The kernel formats the RAM root itself.
;=======================================================================
[BITS 16]
[ORG 0x0000]

KERNEL_PHYS      equ 0x00100000
ARC_BASE         equ 0x00800000
ARC_MAX          equ 0x00C00000          ; 12 MB window
ROOT_BASE        equ 0x01400000          ; 20 MB
ROOT_SECS        equ 65536               ; 32 MB
ROOT_BYTES       equ ROOT_SECS * 512

BOUNCE_SEG       equ 0x2000              ; 32 KB chunk buffer for CD reads

start:
        cli
        mov ax, cs
        mov ds, ax
        mov es, ax
        mov ss, ax
        mov sp, 0xF000
        sti
        cld
        mov [boot_drive], dl

        mov si, msg_banner
        call print

        ; ---- Boot menu ------------------------------------------------
boot_select:
        call boot_menu
        cmp byte [boot_mode], 3          ; "Boot from Hard Disk"
        je chainload_hd

        ; ---- Find and load /KERNEL.BIN --------------------------------
        mov si, name_kernel
        call find_root_file
        jc .fail_kernel
        mov eax, [entry_lba]
        mov [file_lba], eax
        mov eax, [entry_size]
        mov [file_size], eax
        test eax, eax
        jz .fail_kernel
        mov eax, KERNEL_PHYS
        mov [load_dest], eax
        call load_file
        jc .fail_kernel
        mov eax, [file_size]
        mov [kernel_size], eax
        mov si, msg_kernel_ok
        call print

        ; ---- Find and load /LIVE.ARC --------------------------------
        mov si, name_arc
        call find_root_file
        jc .fail_arc
        mov eax, [entry_lba]
        mov [file_lba], eax
        mov eax, [entry_size]
        mov [file_size], eax
        test eax, eax
        jz .fail_arc
        cmp eax, ARC_MAX
        ja .fail_arc
        mov eax, ARC_BASE
        mov [load_dest], eax
        call load_file
        jc .fail_arc
        mov eax, [file_size]
        mov [arc_size], eax
        mov si, msg_arc_ok
        call print

        ; ---- Collect the memory map, then reserve the live regions ----
        call detect_memory
        call reserve_live_regions

        ; ---- Boot info at absolute 0x500 -----------------------------
        ; The kernel reads a fixed block at 0x500, so write it with DS=0.
        ; The loader's own variables live in this segment (0x1000), so read
        ; them first and carry the values in registers.
        push ds
        movzx ebx, byte [boot_drive]
        movzx ecx, word [memory_map_count]
        mov ebp, [arc_size]
        mov esi, [kernel_size]
        mov dl, [boot_mode]
        xor ax, ax
        mov ds, ax
        mov [0x500], ebx
        mov [0x504], ecx
        mov dword [0x508], (0x10000 + memory_map)
        mov dword [0x50C], 1               ; BOOTINFO_LIVE = 1
        mov dword [0x510], ARC_BASE        ; archive base
        mov [0x514], ebp                   ; archive size
        mov dword [0x518], ROOT_BASE       ; RAM root base
        mov dword [0x51C], ROOT_SECS       ; RAM root sectors
        mov [0x520], esi                   ; kernel image size (bytes)
        mov [0x524], dl                    ; boot menu choice (one byte)
        pop ds

        mov si, msg_go
        call print
        jmp enter_pmode

.fail_kernel:
        mov si, msg_nokernel
        jmp .fail
.fail_arc:
        mov si, msg_noarc
        jmp .fail
.fail:
        call print
        mov al, [last_err]
        call print_hex
.halt:
        hlt
        jmp .halt

;-----------------------------------------------------------------------
; find_root_file - locate the file named at DS:SI in the root directory
; Out: [entry_lba], [entry_size]; CF set when not found
;-----------------------------------------------------------------------
find_root_file:
        push si                          ; cd_read clobbers SI; keep the name
        mov eax, 16
        mov di, sector_buf
        call cd_read_sector
        jc .frf_fail_pop
        cmp byte [sector_buf], 1
        jne .frf_fail_pop
        cmp byte [sector_buf + 1], 'C'
        jne .frf_fail_pop
        cmp byte [sector_buf + 2], 'D'
        jne .frf_fail_pop
        cmp byte [sector_buf + 3], '0'
        jne .frf_fail_pop
        mov eax, [sector_buf + 156 + 2]
        mov [dir_lba], eax
        mov eax, [sector_buf + 156 + 10]
        mov [dir_size], eax
        pop si                           ; restore the wanted name
        call find_entry
        jc .frf_fail
        test byte [entry_flags], 0x02     ; must be a file, not a directory
        jnz .frf_fail
        clc
        ret
.frf_fail_pop:
        pop si
.frf_fail:
        stc
        ret

;-----------------------------------------------------------------------
; find_entry - walk the directory at [dir_lba] for the name at DS:SI
;-----------------------------------------------------------------------
find_entry:
        mov eax, [dir_lba]
        mov [fe_lba], eax
        mov eax, [dir_size]
        add eax, 2047
        shr eax, 11
        jz .fe_fail
        mov [fe_left], eax
.fe_sector:
        mov eax, [fe_lba]
        mov di, sector_buf
        push si
        call cd_read_sector
        pop si
        jc .fe_fail
        mov bx, sector_buf
.fe_next:
        movzx eax, byte [bx]
        test al, al
        jz .fe_sector_end
        cmp al, 34
        jb .fe_fail
        movzx ecx, byte [bx + 32]
        test ecx, ecx
        jz .fe_skip
        push si
        call rr_name_matches
        pop si
        jnc .fe_hit
        lea di, [bx + 33]
        movzx ecx, byte [bx + 32]
        push si
        push cx
        call name_matches
        pop cx
        pop si
        jnc .fe_hit
.fe_skip:
        movzx eax, byte [bx]
        add bx, ax
        jmp .fe_next
.fe_sector_end:
        inc dword [fe_lba]
        dec dword [fe_left]
        jnz .fe_sector
.fe_fail:
        stc
        ret
.fe_hit:
        mov eax, [bx + 2]
        mov [entry_lba], eax
        mov eax, [bx + 10]
        mov [entry_size], eax
        mov al, [bx + 25]
        mov [entry_flags], al
        clc
        ret

; Rock Ridge NM name compare (BX = record, DS:SI = wanted name).
rr_name_matches:
        push bx
        push bp
        push di
        movzx eax, byte [bx + 32]
        lea bp, [bx + 33]
        add bp, ax                        ; system use area starts here
        test al, 1
        jz .rr_aligned
        inc bp
.rr_aligned:
        movzx ecx, byte [bx]
        add cx, bx                        ; end of record
.rr_loop:
        mov ax, bp
        add ax, 4
        cmp ax, cx
        ja .rr_no
        cmp byte [bp], 'N'
        jne .rr_next
        cmp byte [bp + 1], 'M'
        jne .rr_next
        movzx eax, byte [bp + 2]
        cmp al, 5
        jb .rr_next
        test byte [bp + 4], 0x06
        jnz .rr_next
        movzx ecx, byte [bp + 2]
        sub ecx, 5
        lea di, [bp + 5]
        push si
.rr_cmp:
        test ecx, ecx
        jz .rr_cmp_end
        mov al, [si]
        test al, al
        jz .rr_cmp_fail
        mov dl, [di]
        call to_upper_al
        xchg al, dl
        call to_upper_al
        cmp al, dl
        jne .rr_cmp_fail
        inc si
        inc di
        dec ecx
        jmp .rr_cmp
.rr_cmp_end:
        cmp byte [si], 0
        jne .rr_cmp_fail
        pop si
        pop di
        pop bp
        pop bx
        clc
        ret
.rr_cmp_fail:
        pop si
.rr_next:
        movzx eax, byte [bp + 2]
        test al, al
        jz .rr_no
        add bp, ax
        jmp .rr_loop
.rr_no:
        pop di
        pop bp
        pop bx
        stc
        ret

; name_matches - compare DS:SI (plain ASCII, NUL-terminated) with the ISO name
; at DS:DI (length ECX, may carry a ";1" version suffix). CF clear on match.
name_matches:
        push si
        push di
        push cx
.nm_loop:
        test cx, cx
        jz .nm_end
        mov al, [si]
        test al, al
        jz .nm_iso_left
        cmp al, ';'
        je .nm_end
        mov dl, [di]
        call to_upper_al
        xchg al, dl
        call to_upper_al
        cmp al, dl
        jne .nm_no
        inc si
        inc di
        dec cx
        jmp .nm_loop
.nm_end:
        cmp byte [si], 0
        jne .nm_no
        clc
        jmp .nm_done
.nm_iso_left:
        cmp byte [di], ';'
        jne .nm_no
        clc
        jmp .nm_done
.nm_no:
        stc
.nm_done:
        pop cx
        pop di
        pop si
        ret

to_upper_al:
        cmp al, 'a'
        jb .tu_done
        cmp al, 'z'
        ja .tu_done
        sub al, 32
.tu_done:
        ret

;-----------------------------------------------------------------------
; load_file - read [file_size] bytes from CD LBA [file_lba] to [load_dest]
;-----------------------------------------------------------------------
load_file:
        ; CD sectors to read = ceil(file_size / 2048)
        mov eax, [file_size]
        add eax, 2047
        shr eax, 11
        mov [cd_left], eax
        mov eax, [file_lba]
        mov [cd_lba], eax
.lf_loop:
        cmp dword [cd_left], 0
        je .lf_done
        ; sectors this pass = min(cd_left, 16)
        mov eax, [cd_left]
        cmp eax, 16
        jbe .lf_size_ok
        mov eax, 16
.lf_size_ok:
        mov [cd_chunk], eax
        ; CD read into BOUNCE_SEG:0 (physical 0x20000), a separate 32 KB
        ; buffer so the 64 KB code segment is never overwritten.
        mov eax, [cd_lba]
        mov [dap_lba], eax
        mov dword [dap_lba + 4], 0
        mov ax, [cd_chunk]
        mov [dap_count], ax
        mov word [dap_off], 0
        mov word [dap_seg], BOUNCE_SEG
        call cd_read
        jc .lf_fail
        ; copy chunk (chunk*2048 bytes) to [load_dest]
        movzx eax, word [cd_chunk]
        shl eax, 11                  ; bytes
        mov [copy_bytes], eax
        ; INT 15/87: source BOUNCE_SEG:0 (physical 0x20000), dest [load_dest].
        ; ES is still this segment, so ES:SI addresses xmem_gdt correctly.
        mov eax, [load_dest]
        mov [xmem_dst + 2], ax
        shr eax, 16
        mov [xmem_dst + 4], al
        mov [xmem_dst + 7], ah
        ; CX = words = copy_bytes / 2
        mov eax, [copy_bytes]
        shr eax, 1
        mov cx, ax
        ; BIOS implementations need not preserve segment registers.
        push ds
        push es
        push ds
        pop es
        mov si, xmem_gdt
        mov ah, 0x87
        int 0x15
        pop es
        pop ds
        jc .lf_fail
        ; advance
        movzx eax, word [cd_chunk]
        add [cd_lba], eax
        sub [cd_left], eax
        mov eax, [copy_bytes]
        add [load_dest], eax
        jmp .lf_loop
.lf_done:
        clc
        ret
.lf_fail:
        stc
        ret

;-----------------------------------------------------------------------
; detect_memory - E820, 24-byte entries into memory_map
;-----------------------------------------------------------------------
detect_memory:
        mov di, memory_map
        xor ebx, ebx
        xor bp, bp
        mov edx, 0x534D4150
.dm_loop:
        cmp bp, 59
        jae .dm_done
        mov edx, 0x534D4150
        mov dword [es:di + 20], 1
        mov eax, 0xE820
        mov ecx, 24
        int 0x15
        jc .dm_done
        cmp eax, 0x534D4150
        jne .dm_done
        cmp ecx, 20
        jl .dm_skip
        inc bp
        add di, 24
.dm_skip:
        test ebx, ebx
        jnz .dm_loop
.dm_done:
        mov [memory_map_count], bp
        ret

;-----------------------------------------------------------------------
; reserve_live_regions - reserve [ARC_BASE, ARC_BASE+ARC_MAX) and
; [ROOT_BASE, ROOT_BASE+ROOT_BYTES) in the E820 map by splitting any usable
; entry they overlap. The kernel's PMM frees only type-1 entries, so marking
; these type-2 keeps the archive and the RAM root out of the allocator while
; they stay identity-mapped (they sit below the top usable entry).
;-----------------------------------------------------------------------
reserve_live_regions:
        ; Reserve the archive window.
        mov dword [rs_base], ARC_BASE
        mov eax, ARC_BASE
        add eax, ARC_MAX
        mov [rs_end], eax
        call reserve_range
        ; Reserve the RAM root window.
        mov dword [rs_base], ROOT_BASE
        mov eax, ROOT_BASE
        add eax, ROOT_BYTES
        mov [rs_end], eax
        call reserve_range
        ret

; reserve_range - split usable entries that overlap [rs_base, rs_end).
; An entry that starts below the window is clamped to end at the window start;
; a type-2 (reserved) entry is appended for the overlap; and the part above the
; window, if any, is appended back as type 1 (usable). The kernel's allocator
; frees only type-1 entries, so this keeps the archive and RAM root out of the
; page allocator while they remain identity-mapped below the top usable entry.
reserve_range:
        mov si, memory_map
        mov ax, [memory_map_count]
        mov [rr_count], ax
.rr_scan:
        cmp word [rr_count], 0
        je .rr_done
        mov eax, [si + 16]          ; type
        cmp eax, 1
        jne .rr_next
        mov eax, [si]               ; base
        mov ebx, [si + 8]           ; length
        test ebx, ebx
        jz .rr_next
        mov edx, eax
        add edx, ebx                ; end
        cmp eax, [rs_end]
        jae .rr_next
        cmp edx, [rs_base]
        jbe .rr_next

        ; Overlap: remember the original extent.
        mov [rr_obase], eax
        mov [rr_oend], edx

        ; If the entry starts below the window, keep [obase, rs_base) usable
        ; in place and append the overlap + tail.
        mov eax, [rr_obase]
        cmp eax, [rs_base]
        jae .rr_inside
        mov [si], eax
        mov eax, [rs_base]
        sub eax, [rr_obase]
        mov [si + 8], eax
        mov dword [si + 16], 1
        mov dword [rr_type], 2
        call rr_append_overlap
        mov dword [rr_type], 1
        call rr_append_tail
        jmp .rr_next
.rr_inside:
        ; Entry starts inside the window: replace it with a reserved entry for
        ; the overlap, then append the tail.
        mov eax, [rr_obase]
        mov [si], eax
        mov edx, [rs_end]
        cmp edx, [rr_oend]
        jbe .rr_len_ok
        mov edx, [rr_oend]
.rr_len_ok:
        sub edx, eax
        mov [si + 8], edx
        mov dword [si + 16], 2
        mov dword [rr_type], 1
        call rr_append_tail
.rr_next:
        add si, 24
        dec word [rr_count]
        jmp .rr_scan
.rr_done:
        ret

; Append a reserved entry for [max(obase, rs_base), min(oend, rs_end)).
rr_append_overlap:
        push si
        mov eax, [rr_obase]
        cmp eax, [rs_base]
        jae .ao_s
        mov eax, [rs_base]
.ao_s:
        mov edx, [rs_end]
        cmp edx, [rr_oend]
        jbe .ao_e
        mov edx, [rr_oend]
.ao_e:
        cmp edx, eax
        jbe .ao_done
        call rr_write_entry
.ao_done:
        pop si
        ret

; Append a usable entry for [rs_end, oend), when non-empty.
rr_append_tail:
        push si
        mov eax, [rs_end]
        cmp eax, [rr_oend]
        jae .at_done
        mov edx, [rr_oend]
        call rr_write_entry
.at_done:
        pop si
        ret

; rr_write_entry - append the entry [EAX, EDX) of type [rr_type].
rr_write_entry:
        push eax
        push edx
        movzx eax, word [memory_map_count]
        cmp eax, 63
        jae .rwe_full
        imul eax, eax, 24
        add ax, memory_map
        mov di, ax
        pop edx
        pop eax
        mov [di], eax
        mov dword [di + 4], 0
        sub edx, eax
        mov [di + 8], edx
        mov dword [di + 12], 0
        mov eax, [rr_type]
        mov [di + 16], eax
        inc word [memory_map_count]
        ret
.rwe_full:
        pop edx
        pop eax
        ret

;-----------------------------------------------------------------------
; enter_pmode - the same flat GDT and jump stage2 uses
;-----------------------------------------------------------------------
enter_pmode:
        cli
        in al, 0x92
        or al, 2
        and al, 0xFE
        out 0x92, al
        lgdt [gdt_descriptor]
        mov eax, cr0
        or eax, 1
        mov cr0, eax
        jmp dword 0x08:(0x10000 + pmode_entry)   ; 32-bit offset: we run at 0x1000:0000

[BITS 32]
pmode_entry:
        mov ax, 0x10
        mov ds, ax
        mov es, ax
        mov fs, ax
        mov gs, ax
        mov ss, ax
        mov esp, 0x9FC00
        cld
        ; Capture the loaded header before the kernel can touch any RAM.
        mov eax, [ARC_BASE]
        mov [0x528], eax
        jmp dword 0x08:0x00100000

[BITS 16]

;-----------------------------------------------------------------------
; cd_read_sector - read one 2048-byte CD sector at EAX into DI (this segment)
;-----------------------------------------------------------------------
cd_read_sector:
        mov [dap_lba], eax
        mov dword [dap_lba + 4], 0
        mov word [dap_count], 1
        mov [dap_off], di
        mov ax, cs
        mov [dap_seg], ax
        call cd_read
        ret

;-----------------------------------------------------------------------
; cd_read - INT 13h AH=42h extended read (2048-byte CD sectors)
;-----------------------------------------------------------------------
cd_read:
%ifdef USB_LIVE
        ; ISO9660 logical sectors are 2048 bytes, USB-HDD EDD sectors 512.
        ; The ISO starts at USB LBA 256, separate from the bootstrap.
        shl dword [dap_lba], 2
        add dword [dap_lba], 256
        shl word [dap_count], 2
%endif
        mov ax, [dap_count]
        mov [read_expected], ax
        mov byte [read_retries], 3
.retry:
        mov ax, [read_expected]
        mov [dap_count], ax
        push ds
        push es
        mov si, dap
        mov dl, [boot_drive]
        mov ah, 0x42
        int 0x13
        pop es
        pop ds
        jc .read_error
        mov ax, [dap_count]
        cmp ax, [read_expected]
        je .ok
        mov ah, 0x09                   ; short transfer
.read_error:
        mov [last_err], ah
        dec byte [read_retries]
        jz .failed
        push ds
        push es
        mov dl, [boot_drive]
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
read_expected: dw 0
read_retries: db 0

;-----------------------------------------------------------------------
; print helpers
;-----------------------------------------------------------------------
print:
        push ax
        push bx
        push si
.next:
        lodsb
        test al, al
        jz .done
        cmp al, 10
        jne .put
        mov ah, 0x0E
        mov al, 13
        mov bx, 0x0007
        int 0x10
        mov al, 10
.put:
        mov ah, 0x0E
        mov bx, 0x0007
        int 0x10
        jmp .next
.done:
        pop si
        pop bx
        pop ax
        ret

print_hex:
        push ax
        push cx
        mov cx, 2
.hx:
        rol al, 4
        push ax
        and al, 0x0F
        cmp al, 10
        jb .dig
        add al, 'A' - 10
        jmp .out
.dig:
        add al, '0'
.out:
        mov ah, 0x0E
        mov bx, 0x0007
        int 0x10
        pop ax
        loop .hx
        pop cx
        pop ax
        ret

print_eax_hex:
        push ax
        push cx
        mov cx, 4
.peh:
        rol eax, 8
        push ax
        call print_hex
        pop ax
        loop .peh
        pop cx
        pop ax
        ret

put_char:
        push ax
        push bx
        mov ah, 0x0E
        mov bx, 0x0007
        int 0x10
        pop bx
        pop ax
        ret

;-----------------------------------------------------------------------
; boot_menu - choose Try / Install / Diagnostics / Boot from Hard Disk
;
; Waits for an explicit numbered selection; it never times out, so a human
; can take as long as they need to choose. The kernel reads [boot_mode]
; (0 try, 1 install, 2 diagnostics) from the boot info; 3 is handled here as
; a chain-load of the first hard disk's MBR.
;-----------------------------------------------------------------------
boot_menu:
        mov si, msg_menu
        call print
.menu_wait:
        xor ah, ah
        int 0x16                        ; AL = ASCII
        mov [menu_key_char], al
        cmp al, '1'
        je .menu_default
        cmp al, '2'
        je .menu_install
        cmp al, '3'
        je .menu_diag
        cmp al, '4'
        je .menu_hd
        jmp .menu_wait
.menu_default:
        mov byte [boot_mode], 0         ; Try
        ret
.menu_install:
        mov byte [boot_mode], 1
        ret
.menu_diag:
        mov byte [boot_mode], 2
        ret
.menu_hd:
        mov byte [boot_mode], 3
        ret

;-----------------------------------------------------------------------
; chainload_hd - read the first hard disk's MBR and jump to it
;-----------------------------------------------------------------------
chainload_hd:
%ifdef USB_LIVE
        ; BIOS may map the USB stick as 0x80. Do not guess another disk.
        mov si, msg_usb_restart
        call print
        jmp boot_select
%endif
        mov si, msg_hd
        call print
        mov dword [hd_dap_lba], 0
        mov dword [hd_dap_lba + 4], 0
        mov word [hd_dap_count], 1
        mov word [hd_dap_off], 0x7C00
        mov word [hd_dap_seg], 0
        mov ah, 0x42
        mov dl, 0x80
        mov si, hd_dap
        int 0x13
        jc .chd_fail
        push es
        xor ax, ax
        mov es, ax
        cmp word [es:0x7DFE], 0xAA55
        pop es
        jne .chd_fail
        cli
        xor ax, ax
        mov ds, ax
        mov es, ax
        mov ss, ax
        mov sp, 0x7C00
        sti
        mov dl, 0x80
        jmp 0x0000:0x7C00
.chd_fail:
        mov si, msg_hd_fail
        call print
        jmp boot_select

hd_dap:
        db 0x10
        db 0
hd_dap_count: dw 1
hd_dap_off:   dw 0x7C00
hd_dap_seg:   dw 0
hd_dap_lba:   dq 0

;-----------------------------------------------------------------------
; data
;-----------------------------------------------------------------------
msg_banner:   db "Mellivora live boot", 13, 10, 0
msg_kernel_ok: db "kernel loaded", 13, 10, 0
msg_arc_ok:    db "archive loaded", 13, 10, 0
msg_go:        db "starting", 13, 10, 0
msg_nokernel:  db "live boot failed: KERNEL.BIN not found or unreadable, status 0x", 0
msg_noarc:     db "live boot failed: LIVE.ARC not found or unreadable, status 0x", 0
name_kernel:   db "KERNEL.BIN", 0
name_arc:      db "LIVE.ARC", 0
msg_menu:      db "  Mellivora OS", 13, 10
               db "  1. Try Mellivora OS", 13, 10
               db "  2. Install Mellivora OS", 13, 10
               db "  3. System Diagnostics", 13, 10
%ifdef USB_LIVE
               db "  4. Return to internal disk (remove USB and restart)", 13, 10
%else
               db "  4. Boot from Hard Disk", 13, 10
%endif
               db "  Choose (1-4): ", 0
%ifdef USB_LIVE
msg_usb_restart: db "Remove USB and restart to boot the internal disk.",13,10,0
%endif
msg_hd:        db "Booting from hard disk...", 13, 10, 0
msg_hd_fail:   db "No bootable hard disk found.", 13, 10, 0

boot_drive: db 0
boot_mode:  db 0
menu_key_char: db 0
last_err:   db 0
dir_lba:    dd 0
dir_size:   dd 0
fe_lba:     dd 0
fe_left:    dd 0
entry_lba:  dd 0
entry_size: dd 0
entry_flags: db 0
file_lba:   dd 0
file_size:  dd 0
load_dest:  dd 0
cd_lba:     dd 0
cd_left:    dd 0
cd_chunk:   dd 0
copy_bytes: dd 0
arc_size:   dd 0
kernel_size: dd 0
memory_map_count: dw 0
rs_base:    dd 0
rs_end:     dd 0
rr_obase:   dd 0
rr_oend:    dd 0
rr_type:    dd 0
rr_count:   dw 0

; INT 15/87 descriptor table: entry 2 = source (BOUNCE_SEG:0, physical
; 0x20000), entry 3 = destination (base filled at runtime).
xmem_gdt:
        times 2*8 db 0
        dw 0xFFFF               ; source limit 0-15
        dw 0x0000               ; source base 0-15
        db 0x02                 ; source base 16-23 (0x20000)
        db 0x93                 ; access: present, DPL0, data R/W
        db 0x00                 ; G=0, 16-bit
        db 0x00                 ; source base 24-31
xmem_dst:
        dw 0xFFFF               ; dest limit 0-15
        dw 0x0000               ; dest base 0-15 (filled)
        db 0x00                 ; dest base 16-23 (filled)
        db 0x93                 ; access
        db 0x00                 ; flags
        db 0x00                 ; dest base 24-31 (filled)
        times 4*8 db 0

align 4
dap:
        db 0x10
        db 0
dap_count: dw 1
dap_off:   dw 0
dap_seg:   dw 0
dap_lba:   dq 0

; GDT (same flat model as stage2)
gdt_start:
        dq 0
        dw 0xFFFF               ; Limit 0:15
        dw 0x0000               ; Base 0:15
        db 0x00                 ; Base 16:23
        db 10011010b            ; Access: present, ring 0, code, exec/read
        db 11001111b            ; Flags: 4KB granularity, 32-bit
        db 0x00                 ; Base 24:31
        dw 0xFFFF
        dw 0x0000
        db 0x00
        db 10010010b            ; Access: present, ring 0, data, read/write
        db 11001111b
        db 0x00
        dw 0xFFFF
        dw 0x0000
        db 0x00
        db 11111010b            ; Access: present, ring 3, code, exec/read
        db 11001111b
        db 0x00
        dw 0xFFFF
        dw 0x0000
        db 0x00
        db 11110010b            ; Access: present, ring 3, data, read/write
        db 11001111b
        db 0x00
        dw 0x0067               ; Limit (104 bytes - 1)
        dw 0x0000
        db 0x00
        db 10001001b            ; Access: present, ring 0, TSS available
        db 0x00
        db 0x00
gdt_end:
gdt_descriptor:
        dw gdt_end - gdt_start - 1
        dd (0x10000 + gdt_start)        ; physical address: we run at 0x1000:0000

sector_buf: times 2048 db 0
memory_map:
        times 64 * 24 db 0

        times (64 * 1024) - ($ - $$) db 0

; SPDX-License-Identifier: GPL-3.0-only
; Single CPU, interrupts off, flat protected mode, no normal PC boot path.
; The validated handoff owns the fixed RAM windows. Only the RAM disk and
; a narrowly scoped, polling USB controller may be used here.
ATV_PHASE       equ BOOTINFO_BASE + 0x50
ATV_FREE_PAGES  equ BOOTINFO_BASE + 0x54
ATV_IR_STATUS   equ BOOTINFO_BASE + 0x58
ATV_IR_EVENT    equ BOOTINFO_BASE + 0x5C
ATV_IR_COUNT    equ BOOTINFO_BASE + 0x60
ATV_IR_TEST     equ BOOTINFO_BASE + 0x64
ATV_ROOT_MAGIC  equ BOOTINFO_BASE + 0x68
ATV_LOG_PTR     equ BOOTINFO_BASE + 0x6C
ATV_LOG_LEN     equ BOOTINFO_BASE + 0x70
ATV_CMD_COUNT   equ BOOTINFO_BASE + 0x74
ATV_FAULT_STACK equ BOOTINFO_BASE + 0x78

atv1_controlled_entry:
        cli
        cld
        mov edi, ATV_PHASE
        xor eax, eax
        mov ecx, 15
        rep stosd
        mov dword [ATV_PHASE], 1
        ; Refuse a viewport too small for our fixed diagnostic cells.
        cmp dword [BOOTINFO_BASE + 0x38], 480
        jb atv1_halt
        cmp dword [BOOTINFO_BASE + 0x3C], 240
        jb atv1_halt
        mov edi, bss_start
        mov ecx, bss_end - bss_start
        xor eax, eax
        rep stosb
        ; All exceptions stop locally, never dispatch PC IRQ/syscall paths.
        mov edi, idt_table
        mov ecx, 256
        mov eax, atv1_fault
.idt:
        mov word [edi], ax
        mov word [edi + 2], 8
        mov word [edi + 4], 0x8E00
        mov edx, eax
        shr edx, 16
        mov word [edi + 6], dx
        add edi, 8
        loop .idt
        lidt [atv1_idtr]
        mov dword [ATV_LOG_PTR], atv1_log
        call atv1_screen_reset
        mov esi, atv1_title
        call vga_print
        call cpu_detect                  ; no long-mode GS MSRs on Pentium M
        call pmm_init
        call pmm_count_free
        mov [ATV_FREE_PAGES], eax
        cmp eax, 4096
        jb atv1_fail
        call fi_init
        call kmem_init
        mov dword [ATV_PHASE], 2
        mov esi, atv1_mem_ok
        call vga_print

        mov dword [live_mode], 1
        mov eax, [BOOTINFO_ARC_BASE]
        mov [live_arc_base], eax
        mov eax, [BOOTINFO_ARC_SIZE]
        mov [live_arc_size], eax
        mov eax, [BOOTINFO_ROOT_BASE]
        mov [live_root_base], eax
        mov eax, [BOOTINFO_ROOT_SECS]
        mov [live_root_sects], eax
        mov eax, [BOOTINFO_KERNEL_SIZE]
        mov [live_kernel_size], eax
        ; This allocation is ours, not firmware memory or a real disk.
        mov edi, [live_root_base]
        mov ecx, 32 * 1024 * 1024 / 4
        xor eax, eax
        rep stosd
        call blk_cache_init
        call pc_init
        call ata_setup_live_device
        call live_boot_init
        jc atv1_fail
        call hbfs_init
        cmp dword [hbfs_mounted], 1
        jne atv1_fail
        cmp dword [hbfs_read_only], 0
        jne atv1_fail
        mov eax, HBFS_SUPERBLOCK_LBA
        call atv1_ram_magic
        cmp eax, HBFS4_MAGIC
        jne atv1_fail
        mov [ATV_ROOT_MAGIC], eax
        mov dword [ATV_PHASE], 3
        call atv1_ir_selftest
        test eax, eax
        jnz atv1_fail
        mov dword [ATV_IR_TEST], 0x49524F4B  ; IROK
        call atv1_ir_reset
        call atv1_screen_reset
        mov esi, atv1_title
        call vga_print
        mov esi, atv1_ready
        call vga_print
        mov dword [current_dir_lba], HBFS_ROOT_DIR_START
        mov dword [current_dir_sects], HBFS_ROOT_DIR_SECTS
        mov byte [current_dir_name], '/'
        mov byte [current_dir_name+1], 0
        mov dword [dir_depth], 0
        mov esi, atv1_usb_search
        call vga_print
        call atv1_usb_find
        mov [ATV_IR_STATUS], eax
        mov dword [ATV_PHASE], 4
        mov esi, atv1_input_ready
        call vga_print
%ifdef ATV1_RESIDENT_G3
        call atv1_process_init
%endif
        jmp atv1_shell
atv1_ram_magic:
        shl eax, 9
        add eax, [live_root_base]
        mov eax, [eax]
        ret
atv1_fault:
        cld
        mov esi, esp
        mov edi, ATV_FAULT_STACK
        mov ecx, 5
        rep movsd
        or dword [ATV_PHASE], 0xC0000000
        jmp atv1_halt
atv1_fail:
        or dword [ATV_PHASE], 0x80000000
        mov esi, atv1_failed
        call vga_print
atv1_halt:
        cli
        hlt
        jmp atv1_halt

; Render 5x7 glyphs at 2x into 12x16 cells, preserving the green entry stripe.
; Fixed 36x12 viewport fits even the smallest accepted 480x240 display.
%ifdef ATV1_RESIDENT_G3
%include "Experiment/AppleTV1/boot/controlled/console_g3.inc"
%else
atv1_screen_reset:
        pushad
        mov edi, [BOOTINFO_BASE + 0x30]
        mov ebx, [BOOTINFO_BASE + 0x34]
        lea edi, [edi + ebx * 8]
        mov edx, [BOOTINFO_BASE + 0x3C]
        sub edx, 8
        mov eax, 0x00101D29
        mov esi, [BOOTINFO_BASE + 0x38]
        shl esi, 2
        sub ebx, esi
.row:
        mov ecx, [BOOTINFO_BASE + 0x38]
        rep stosd
        add edi, ebx
        dec edx
        jnz .row
        mov dword [atv1_col], 0
        mov dword [atv1_row], 0
        popad
        ret

atv1_putchar:
        pushad
        mov ebx, [ATV_LOG_LEN]
        cmp ebx, 8191
        jae .logged
        mov [atv1_log+ebx], al
        inc dword [ATV_LOG_LEN]
.logged:
        cmp al, 8
        je .backspace
        cmp al, 13
        je .cr
        cmp al, 10
        je .nl
        cmp al, 32
        jb .out
        movzx ebp, al
        cmp dword [atv1_col], 36
        jb .draw
        call .advance
.draw:
        mov eax, [atv1_row]
        shl eax, 4
        add eax, 24
        imul eax, [BOOTINFO_BASE + 0x34]
        mov edi, [BOOTINFO_BASE + 0x30]
        add edi, eax
        mov eax, [atv1_col]
        imul eax, 48
        add edi, eax
        add edi, 96
        cmp ebp, 'a'
        jb .upper
        cmp ebp, 'z'
        ja .upper
        sub ebp, 32
.upper:
        mov esi, atv1_glyph_blank
        cmp ebp, ' '
        je .glyph
        mov esi, atv1_glyph_question
        cmp ebp, '0'
        jb .punct
        cmp ebp, '9'
        jbe .number
        cmp ebp, 'A'
        jb .punct
        cmp ebp, 'Z'
        ja .punct
        sub ebp, 'A' - 10
        jmp .index
.number:
        sub ebp, '0'
.index:
        imul ebp, 7
        lea esi, [atv1_glyph_table + ebp]
        jmp .glyph
.punct:
        mov edx, 0
.punc_loop:
        cmp edx, atv1_punctuation_end-atv1_punctuation
        jae .glyph
        mov eax, ebp
        cmp al, [atv1_punctuation+edx]
        je .punc_found
        inc edx
        jmp .punc_loop
.punc_found:
        imul edx, 7
        lea esi, [atv1_punctuation_glyphs+edx]
.glyph:
        mov ebp, 0
.scan:
        xor ebx, ebx
        cmp ebp, 14
        jae .pixels
        mov eax, ebp
        shr eax, 1
        movzx ebx, byte [esi + eax]
        ; Expand each of five bits as two pixels.
.pixels:
        mov ecx, 10
        shl ebx, 5
.pix:
        mov eax, 0x00101D29
        test ebx, 0x200
        jz .put
        mov eax, 0x00E7F4F1
.put:
        stosd
        test ecx, 1
        jnz .same
        shl ebx, 1
.same:
        loop .pix
        mov eax, 0x00101D29
        stosd
        stosd
        add edi, [BOOTINFO_BASE + 0x34]
        sub edi, 48
        inc ebp
        cmp ebp, 16
        jb .scan
        inc dword [atv1_col]
        jmp .out
.backspace:
        cmp dword [atv1_col], 0
        jne .back_one
        cmp dword [atv1_row], 0
        je .out
        dec dword [atv1_row]
        mov dword [atv1_col], 36
.back_one:
        dec dword [atv1_col]
        mov ebp, ' '
        ; Render a blank without altering the logical cursor.
        push dword [atv1_col]
        mov al, ' '
        call atv1_putchar
        pop dword [atv1_col]
        jmp .out
.nl:
        call .advance
        jmp .out
.cr:
        mov dword [atv1_col], 0
        jmp .out
.advance:
        mov dword [atv1_col], 0
        inc dword [atv1_row]
        cmp dword [atv1_row], 12
        jb .out_advance
        ; Scroll only the fixed text rectangle, preserve stripe and padding.
        pushad
        mov ebx, [BOOTINFO_BASE+0x34]
        mov edi, [BOOTINFO_BASE+0x30]
        imul eax, ebx, 24
        add edi, eax
        add edi, 96
        mov esi, edi
        imul eax, ebx, 16
        add esi, eax
        mov edx, 176
.scroll:
        mov ecx, 36*12
        rep movsd
        add esi, ebx
        add edi, ebx
        sub esi, 36*48
        sub edi, 36*48
        dec edx
        jnz .scroll
        mov edx, 16
.blank_last:
        mov ecx, 36*12
        mov eax, 0x00101D29
        rep stosd
        add edi, ebx
        sub edi, 36*48
        dec edx
        jnz .blank_last
        popad
        mov dword [atv1_row], 11
.out_advance:
        ret
.out:
        popad
        ret

%endif

atv1_idtr: dw 256 * 8 - 1
           dd idt_table
atv1_col: dd 0
atv1_row: dd 0
%ifdef ATV1_RESIDENT_G3
atv1_title: db "Mellivora/OS",10,"Honey Badger Universe | Apple TV 1",10,10,0
%else
atv1_title: db "MELLIVORA/OS - APPLE TV 1",10,0
%endif
atv1_mem_ok: db "RAM ALLOCATOR READY",10,0
atv1_ready: db "CONTROLLED RAM BOOT READY",10,"HBFS LIVE ARCHIVE MOUNTED",10,"NO PHYSICAL DISK ACCESS",10,0
atv1_usb_search: db "SEARCHING FOR USB INPUT",10,0
%ifdef ATV1_RESIDENT_G3
atv1_input_ready: db "Keyboard ready. Type help for commands.",10,10,0
%else
atv1_input_ready: db "RAM CONSOLE: TYPE HELP",10,0
%endif
atv1_remote_ready: db "IR READY - PRESS A REMOTE BUTTON",10,0
atv1_remote_missing: db "NO SUPPORTED IR RECEIVER ACTIVE",10,0
atv1_failed: db "CONTROLLED BOOT FAILED",10,0
atv1_events: dd 0, atv1_menu, atv1_play, atv1_right, atv1_left, atv1_up, atv1_down, atv1_select
atv1_menu: db "MENU",10,0
atv1_play: db "PLAY/PAUSE",10,0
atv1_right: db "RIGHT",10,0
atv1_left: db "LEFT",10,0
atv1_up: db "UP",10,0
atv1_down: db "DOWN",10,0
atv1_select: db "SELECT",10,0
atv1_glyph_blank: db 0,0,0,0,0,0,0
atv1_glyph_question: db 14,17,1,2,4,0,4
atv1_glyph_dash: db 0,0,0,31,0,0,0
atv1_glyph_table:
        db 14,17,19,21,25,17,14
        db 4,12,4,4,4,4,14
        db 14,17,1,2,4,8,31
        db 30,1,1,14,1,1,30
        db 2,6,10,18,31,2,2
        db 31,16,16,30,1,1,30
        db 14,16,16,30,17,17,14
        db 31,1,2,4,8,8,8
        db 14,17,17,14,17,17,14
        db 14,17,17,15,1,1,14
        db 14,17,17,31,17,17,17
        db 30,17,17,30,17,17,30
        db 14,17,16,16,16,17,14
        db 30,17,17,17,17,17,30
        db 31,16,16,30,16,16,31
        db 31,16,16,30,16,16,16
        db 14,17,16,23,17,17,15
        db 17,17,17,31,17,17,17
        db 14,4,4,4,4,4,14
        db 7,2,2,2,2,18,12
        db 17,18,20,24,20,18,17
        db 16,16,16,16,16,16,31
        db 17,27,21,21,17,17,17
        db 17,25,21,19,17,17,17
        db 14,17,17,17,17,17,14
        db 30,17,17,30,16,16,16
        db 14,17,17,17,21,18,13
        db 30,17,17,30,20,18,17
        db 15,16,16,14,1,1,30
        db 31,4,4,4,4,4,4
        db 17,17,17,17,17,17,14
        db 17,17,17,17,17,10,4
        db 17,17,17,21,21,27,17
        db 17,17,10,4,10,17,17
        db 17,17,10,4,4,4,4
        db 31,1,2,4,8,16,31

atv1_punctuation: db "-:./>_+*=!,()'[]"
atv1_punctuation_end:
atv1_punctuation_glyphs:
        db 0,0,0,31,0,0,0
        db 0,4,4,0,4,4,0
        db 0,0,0,0,0,4,4
        db 1,1,2,4,8,16,16
        db 16,8,4,2,4,8,16
        db 0,0,0,0,0,0,31
        db 0,4,4,31,4,4,0
        db 0,21,14,31,14,21,0
        db 0,0,31,0,31,0,0
        db 4,4,4,4,4,0,4
        db 0,0,0,0,4,4,8
        db 2,4,8,8,8,4,2
        db 8,4,2,2,2,4,8
        db 4,4,8,0,0,0,0
        db 14,8,8,8,8,8,14
        db 14,2,2,2,2,2,14
atv1_log: times 8192 db 0
%include "Experiment/AppleTV1/boot/controlled/shell.inc"

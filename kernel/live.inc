;=======================================================================
; live.inc - the live optical boot root
;
; A live CD boots the kernel with no hard disk. The loader reserves a RAM
; region for the root volume and loads a file-level archive (built by
; tools/build_live_archive.py) next to it. This module:
;
;   * live_boot_init  - format the RAM region as HBFS and populate it from
;                       the archive, file by file;
;   * live_populate   - walk the archive, create directories, create files,
;                       and verify the archive's own CRC-32C;
;
; Everything writes through the ATA data path, which in live mode is the RAM
; backend (kernel/ata.inc, ATA_T_RAM), so hbfs_format, hbfs_mkdir and
; hbfs_create_file build a real filesystem without ever touching a disk.
;
; Archive layout (MVAR, all integers little-endian):
;   +0   "MVAR"
;   +4   entry count
;   +8   archive CRC-32C over every byte from +12 to the end
;   +12  entries; each is a 16-byte header followed by two NUL-terminated
;        strings (parent path, basename):
;          +0 parent_len  +1 name_len  +2 type(0=dir,1=file)  +3 reserved
;          +4 size (file bytes)   +8 reserved (0)
;          +12 data_off (file bytes' offset from the archive start; 0 for dir)
;          +16 parent path, NUL   then basename, NUL
;   after the entries: file data blobs, each at its data_off.
;=======================================================================

ARC_MAGIC       equ 0x5241564D          ; 'MVAR' in memory order
ARC_HDR         equ 16
ARC_OFF_SIZE    equ 4
ARC_OFF_DATA    equ 12

;-----------------------------------------------------------------------
; live_boot_init - format and populate the RAM root
;   Out: CF clear on success
;-----------------------------------------------------------------------
live_boot_init:
        pushad
        ; The volume must at least cover the fixed HBFS front matter plus the
        ; journal and a little data room, or the formatter would write past
        ; the reserved region.
        mov eax, [live_root_sects]
        cmp eax, HBFS_DATA_START + (HBFS_JOURNAL_BLOCKS * HBFS_SECTORS_PER_BLK) + 64
        jbe .lbi_small

        ; Data blocks the RAM volume can hold, from the same fixed front matter
        ; a disk volume uses. hbfs_format reads this back and mounts it, so the
        ; geometry must agree with the volume's actual size.
        sub eax, HBFS_DATA_START
        shr eax, 3                      ; / HBFS_SECTORS_PER_BLK
        mov [hbfs_format_blocks], eax

        call hbfs_format
        jc .lbi_fail
        call live_populate
        jc .lbi_fail

        ; The root directory is now populated; make sure the mounted state the
        ; formatter left behind is what hbfs_init will re-establish, and that
        ; the cwd points at the root rather than wherever populate left it.
        mov dword [current_dir_lba], HBFS_ROOT_DIR_START
        mov dword [current_dir_sects], HBFS_ROOT_DIR_SECTS
        mov byte [current_dir_name], '/'
        mov byte [current_dir_name + 1], 0
        mov dword [dir_depth], 0
        popad
        clc
        ret
.lbi_small:
        mov esi, msg_live_small
        call serial_print
        jmp .lbi_fail
.lbi_fail:
        mov esi, msg_live_fail
        call serial_print
        popad
        stc
        ret

;-----------------------------------------------------------------------
; live_populate - create every directory and file the archive names
;   Out: CF clear on success
;-----------------------------------------------------------------------
live_populate:
        pushad
        mov dword [.lp_cur], 0
        mov dword [.lp_total], 0
        mov dword [.lp_count], 0
        mov dword [.lp_reason], 1
        cmp dword [live_arc_size], 12
        jb .lp_bad
        mov esi, [live_arc_base]
        cmp dword [esi + 0], ARC_MAGIC
        jne .lp_bad
        mov dword [.lp_reason], 2

        ; Truncation and bounds: the archive must fit where the loader said it
        ; is, and its CRC is over exactly the bytes this run is about to read.
        mov eax, [esi + 4]
        mov [.lp_count], eax
        mov [.lp_total], eax
        cmp eax, 4096
        ja .lp_bad                      ; a sane ceiling for a live archive

        ; Verify the archive CRC before trusting any of it.
        mov eax, [esi + 8]
        mov [.lp_crc], eax
        mov eax, [live_arc_base]
        add eax, 12
        mov ecx, [live_arc_size]
        sub ecx, 12
        jc .lp_bad
        call crc32c
        mov [.lp_actual_crc], eax
        cmp eax, [.lp_crc]
        jne .lp_crc_bad

        mov eax, [live_arc_base]
        add eax, 12
        mov [.lp_cur], eax

.lp_loop:
        cmp dword [.lp_count], 0
        je .lp_ok
        mov dword [.lp_reason], 4
        mov esi, [.lp_cur]
        mov eax, esi
        sub eax, [live_arc_base]
        jc .lp_bad
        add eax, ARC_HDR
        jc .lp_bad
        cmp eax, [live_arc_size]
        ja .lp_bad

        movzx eax, byte [esi + 0]       ; parent_len
        movzx ebx, byte [esi + 1]       ; name_len
        movzx edx, byte [esi + 2]       ; type
        mov [.lp_type], edx
        mov ecx, [esi + ARC_OFF_SIZE]
        mov [.lp_size], ecx
        mov ecx, [esi + ARC_OFF_DATA]
        add ecx, [live_arc_base]
        mov [.lp_data], ecx

        lea edi, [esi + ARC_HDR]        ; parent path
        lea ebp, [esi + ARC_HDR + eax + 1]  ; basename
        mov [.lp_name], ebp
        lea ecx, [ebp + ebx + 1]        ; next entry
        mov [.lp_next], ecx
        sub ecx, [live_arc_base]
        jc .lp_bad
        cmp ecx, [live_arc_size]
        ja .lp_bad
        cmp dword [.lp_type], 1
        ja .lp_bad
        cmp byte [ebp - 1], 0
        jne .lp_bad
        cmp byte [ebp + ebx], 0
        jne .lp_bad

        ; A file whose data reaches past the archive would read the loader's
        ; other reservations; refuse it rather than copy garbage.
        cmp dword [.lp_type], 0
        je .lp_no_bounds
        mov eax, [esi + ARC_OFF_DATA]
        add eax, [.lp_size]
        jc .lp_bad
        cmp eax, [live_arc_size]
        ja .lp_bad
.lp_no_bounds:

        ; chdir to the parent (absolute or relative), then create the entry.
        mov dword [.lp_reason], 5
        mov esi, edi
        call cmd_cd_internal
        test eax, eax
        jnz .lp_bad

        cmp byte [live_verify_only], 0
        je .lp_create
        mov dword [.lp_reason], 8
        call inst_verify_archive_entry
        jc .lp_bad
        jmp .lp_advance
.lp_create:
        cmp dword [.lp_type], 0
        je .lp_mkdir
        mov dword [.lp_reason], 6
        mov edx, FTYPE_FILE
        mov esi, [.lp_name]
        mov ecx, [.lp_size]
        mov edi, [.lp_data]
        call hbfs_create_file
        jnc .lp_advance
        ; The archive was already bounds/CRC checked. Distinguish creation
        ; or I/O failure from an invalid archive without changing the gate.
        mov esi, .lp_file_label
        call serial_print
        mov esi, [.lp_name]
        call serial_print
        mov esi, .lp_size_label
        call serial_print
        mov eax, [.lp_size]
        call serial_print_dec
        mov esi, .lp_hbfs_label
        call serial_print
        movzx eax, byte [hbfs_last_err]
        call serial_print_dec
        mov esi, live_progress_nl
        call serial_print
        jmp .lp_bad
.lp_mkdir:
        mov dword [.lp_reason], 7
        mov esi, [.lp_name]
        call hbfs_mkdir
        jc .lp_bad
.lp_advance:
        mov esi, [.lp_next]
        mov [.lp_cur], esi
        dec dword [.lp_count]
        cmp byte [live_install_progress], 0
        je .lp_loop
        mov eax, [.lp_total]
        sub eax, [.lp_count]
        test eax, 127
        jnz .lp_loop
        mov esi, live_progress_msg
        call vga_print
        call serial_print
        mov eax, [.lp_total]
        sub eax, [.lp_count]
        call vga_print_dec
        mov eax, [.lp_total]
        sub eax, [.lp_count]
        call serial_print_dec
        mov esi, live_progress_of
        call vga_print
        call serial_print
        mov eax, [.lp_total]
        call vga_print_dec
        mov eax, [.lp_total]
        call serial_print_dec
        mov esi, live_progress_nl
        call vga_print
        call serial_print
        jmp .lp_loop

.lp_crc_bad:
        mov dword [.lp_reason], 3
        mov esi, msg_live_crc
        call vga_print
        call serial_print
        mov esi, .lp_crc_label
        call vga_print
        mov eax, [.lp_crc]
        call vga_print_hex
        mov al, 32
        call vga_putchar
        mov eax, [.lp_actual_crc]
        call vga_print_hex
        call vga_newline
.lp_bad:
        mov esi, .lp_error_label
        call vga_print
        call serial_print
        mov eax, [.lp_reason]
        call vga_print_dec
        call serial_print_dec
        mov esi, .lp_entry_label
        call vga_print
        call serial_print
        mov eax, [.lp_total]
        sub eax, [.lp_count]
        call vga_print_dec
        call serial_print_dec
        call vga_newline
        mov esi, .lp_magic_label
        call vga_print
        mov eax, [BOOTINFO_ARC_HEADER]
        call vga_print_hex
        mov al, 32
        call vga_putchar
        mov eax, [live_dx_before]
        call vga_print_hex
        mov al, 32
        call vga_putchar
        mov eax, [live_dx_after]
        call vga_print_hex
        mov al, 32
        call vga_putchar
        mov eax, [live_arc_base]
        mov eax, [eax]
        call vga_print_hex
        call vga_newline
        mov esi, .lp_base_label
        call vga_print
        mov eax, [live_arc_base]
        call vga_print_hex
        mov al, 32
        call vga_putchar
        mov eax, [live_arc_size]
        call vga_print_hex
        call vga_newline
        mov esi, msg_live_bad
        call vga_print
        call serial_print
        popad
        stc
        ret
.lp_ok:
        cmp byte [live_verify_only], 0
        jne .lp_verified
        mov esi, msg_live_ok
        call serial_print
.lp_verified:
        popad
        clc
        ret

.lp_reason: dd 0
.lp_actual_crc: dd 0
.lp_crc_label: db "LIVE: CRC expected / actual: ",0
.lp_error_label: db "LIVE: error code ",0
.lp_entry_label: db " at entry ",0
.lp_file_label: db "LIVE: create failed for ",0
.lp_size_label: db " size=",0
.lp_hbfs_label: db " hbfs_error=",0
.lp_magic_label: db "LIVE: magic loader/pre/post PMM/now: ",0
.lp_base_label: db "LIVE: archive address / bytes (hex): ",0
.lp_count: dd 0
.lp_cur:   dd 0
.lp_next:  dd 0
.lp_name:  dd 0
.lp_type:  dd 0
.lp_size:  dd 0
.lp_data:  dd 0
.lp_crc:   dd 0

live_verify_only: db 0
live_install_progress: db 0
live_progress_msg: db "  Installed archive entries: ",0
live_progress_of: db " / ",0
live_progress_nl: db 10,0
live_populate.lp_total: dd 0

live_dx_before: dd 0
live_dx_after: dd 0

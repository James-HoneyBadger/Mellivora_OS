;=======================================================================
; install.inc - the native file-by-file installer (Phase 03)
;
; Runs inside the live environment (`install` at the shell). It never copies
; a prepared disk image: it selects one real ATA disk, formats it as HBFS with
; a geometry derived from the disk's actual capacity, creates every directory
; and file from the live archive one by one, writes the boot loader and the
; kernel as separate components, verifies the result, and only then offers to
; restart. The live RAM root stays mounted throughout - the selected device is
; switched back when the installer is done, and a sentinel disk is never
; written unless it is the explicitly confirmed target.
;
; ABI notes for the helpers it reuses:
;   ata_select_index   EAX = slot, CF=1 when not a usable ATA disk
;   ata_read_sectors   EAX = LBA, ECX = count, EDI = dest, CF on error
;   ata_write_sectors  EAX = LBA, ECX = count, ESI = src,  CF on error
;   hbfs_format        uses [hbfs_format_blocks]; CF on failure
;   hbfs_mkdir         ESI = name (current dir), CF on failure
;   hbfs_create_file   ESI = name, EDX = type, ECX = size, EDI = data
;   live_populate      walks the MVAR archive into the selected device
;=======================================================================

INSTALL_MIN_SECTORS equ HBFS_DATA_START + (HBFS_JOURNAL_BLOCKS * HBFS_SECTORS_PER_BLK) + 256

;-----------------------------------------------------------------------
; install_entry - the `install` shell command
;-----------------------------------------------------------------------
install_entry:
        pushad
        mov esi, msg_inst_welcome
        call vga_print
        mov esi, msg_inst_welcome_ser
        call serial_print

        ; Enumerate the real ATA disks the boot probe found. The live RAM root
        ; lives in its own slot, so the four real records are still there.
        call inst_enumerate
        cmp dword [inst_count], 0
        jne .inst_have_targets
        mov esi, msg_inst_no_disk
        call vga_print
        call serial_print
        jmp .inst_out

.inst_have_targets:
        mov dword [inst_choice], 0
        call inst_print_targets             ; preserve serial enumeration
.inst_choose:
        call inst_wizard_header
        mov esi, wizard_select
        call vga_print
        xor ebx, ebx
.inst_draw:
        cmp ebx, [inst_count]
        jae .inst_nav
        mov eax, [inst_targets + ebx*4]
        mov [inst_slot], eax
        cmp ebx, [inst_choice]
        jne .inst_normal
        mov byte [vga_color], 0x70
        mov al, '>'
        call vga_putchar
        jmp .inst_draw_disk
.inst_normal:
        mov al, ' '
        call vga_putchar
.inst_draw_disk:
        call inst_show_target
        call vga_reset_color
        inc ebx
        jmp .inst_draw
.inst_nav:
        mov esi, wizard_nav
        call vga_print
.inst_key:
        call kb_getchar
        cmp al, 0x1B
        je .inst_cancel
        cmp al, 'c'
        je .inst_cancel
        cmp al, 'C'
        je .inst_cancel
        cmp al, KEY_UP
        je .inst_up
        cmp al, KEY_DOWN
        je .inst_down
        cmp al, 0x0D
        je .inst_selected
        cmp al, 0x0A
        je .inst_selected
        jmp .inst_key
.inst_up:
        cmp dword [inst_choice], 0
        je .inst_key
        dec dword [inst_choice]
        jmp .inst_choose
.inst_down:
        mov eax, [inst_choice]
        inc eax
        cmp eax, [inst_count]
        jae .inst_key
        mov [inst_choice], eax
        jmp .inst_choose
.inst_selected:
        mov eax, [inst_choice]
        mov eax, [inst_targets + eax*4]
        mov [inst_slot], eax
        mov byte [inst_confirm_choice], 0
        mov esi, msg_inst_confirm_ser
        call serial_print
.inst_confirm_draw:
        call inst_wizard_header
        mov esi, wizard_confirm
        call vga_print
        call inst_show_target
        call vga_set_warn
        mov esi, wizard_warning
        call vga_print
        call vga_reset_color
        cmp byte [inst_confirm_choice], 0
        jne .inst_erase_highlight
        mov byte [vga_color], 0x70
.inst_erase_highlight:
        mov esi, wizard_back
        call vga_print
        call vga_reset_color
        cmp byte [inst_confirm_choice], 1
        jne .inst_buttons
        mov byte [vga_color], 0x70
.inst_buttons:
        mov esi, wizard_erase
        call vga_print
        call vga_reset_color
        mov esi, wizard_confirm_nav
        call vga_print
.inst_confirm_key:
        call kb_getchar
        cmp al, 0x1B
        je .inst_choose
        cmp al, 'c'
        je .inst_cancel
        cmp al, 'C'
        je .inst_cancel
        cmp al, KEY_LEFT
        je .inst_back_choice
        cmp al, KEY_RIGHT
        je .inst_erase_choice
        cmp al, 0x0D
        je .inst_confirm_enter
        cmp al, 0x0A
        je .inst_confirm_enter
        jmp .inst_confirm_key
.inst_back_choice:
        mov byte [inst_confirm_choice], 0
        jmp .inst_confirm_draw
.inst_erase_choice:
        mov byte [inst_confirm_choice], 1
        jmp .inst_confirm_draw
.inst_confirm_enter:
        cmp byte [inst_confirm_choice], 1
        jne .inst_choose
        call inst_wizard_header
        mov esi, wizard_progress
        call vga_print

        ; ---- The actual install --------------------------------------
        mov esi, msg_inst_start
        call vga_print
        call serial_print
        mov esi, msg_inst_kern_size
        call serial_print
        mov eax, [live_kernel_size]
        call serial_print_dec
        mov al, 0x0A
        call serial_putchar
        call inst_perform
        jc .inst_failed

        mov esi, msg_inst_ok
        call serial_print
        mov byte [inst_finish_choice], 0
.inst_finish_draw:
        call inst_wizard_header
        call vga_set_success
        mov esi, msg_inst_ok
        call vga_print
        call vga_reset_color
        mov esi, wizard_finish_help
        call vga_print
        cmp byte [inst_finish_choice], 0
        jne .inst_finish_restart
        mov byte [vga_color], 0x70
.inst_finish_restart:
        mov esi, wizard_shutdown
        call vga_print
        call vga_reset_color
        cmp byte [inst_finish_choice], 1
        jne .inst_finish_buttons
        mov byte [vga_color], 0x70
.inst_finish_buttons:
        mov esi, wizard_restart
        call vga_print
        call vga_reset_color
        mov esi, wizard_finish_nav
        call vga_print
.inst_finish_key:
        call kb_getchar
        cmp al, KEY_LEFT
        je .inst_finish_left
        cmp al, KEY_RIGHT
        je .inst_finish_right
        cmp al, 0x0D
        je .inst_finish_enter
        cmp al, 0x0A
        je .inst_finish_enter
        jmp .inst_finish_key
.inst_finish_left:
        mov byte [inst_finish_choice], 0
        jmp .inst_finish_draw
.inst_finish_right:
        mov byte [inst_finish_choice], 1
        jmp .inst_finish_draw
.inst_finish_enter:
        cmp byte [inst_finish_choice], 1
        je .inst_reboot
        call cmd_shutdown
        jmp .inst_out
.inst_reboot:
        call cmd_reboot
        jmp .inst_out

.inst_cancel:
        mov esi, msg_inst_cancel
        call vga_print
        call serial_print
        jmp .inst_out
.inst_failed:
        mov esi, msg_inst_fail
        call vga_print
        call serial_print
.inst_out:
        call vga_reset_color
        popad
        ret

inst_wizard_header:
        pushad
        call vga_clear
        mov byte [vga_color], 0x1F
        mov esi, wizard_title
        call vga_print
        call vga_reset_color
        call vga_newline
        popad
        ret

;-----------------------------------------------------------------------
; inst_enumerate - collect the slot indices of real ATA disks
;-----------------------------------------------------------------------
inst_enumerate:
        mov dword [inst_count], 0
        xor ebx, ebx                    ; slot
.ien_loop:
        cmp ebx, ATA_DEV_SLOTS
        jae .ien_done
        mov eax, ebx
        imul eax, ATA_DEV_RECSIZE
        lea edi, [ata_dev_table + eax]
        cmp dword [edi + ATA_DEV_PRESENT], 0
        je .ien_next
        cmp dword [edi + ATA_DEV_TYPE], ATA_T_ATA
        jne .ien_next
        mov eax, [inst_count]
        cmp eax, 4
        jae .ien_done
        mov [inst_targets + eax * 4], ebx
        inc dword [inst_count]
.ien_next:
        inc ebx
        jmp .ien_loop
.ien_done:
        ret

;-----------------------------------------------------------------------
; inst_print_targets - list each disk with identity and capacity
;-----------------------------------------------------------------------
inst_print_targets:
        pushad
        mov esi, msg_inst_targets_ser
        call serial_print
        mov eax, [inst_count]
        call serial_print_dec
        mov al, 0x0A
        call serial_putchar

        mov esi, msg_inst_targets_hdr
        call vga_print
        xor ebx, ebx
.ipt_loop:
        cmp ebx, [inst_count]
        jae .ipt_done
        mov eax, [inst_targets + ebx * 4]
        mov [inst_slot], eax
        call inst_show_target
        inc ebx
        jmp .ipt_loop
.ipt_done:
        popad
        ret

;-----------------------------------------------------------------------
; inst_show_target - print slot, model and capacity of inst_slot on VGA+COM1
;-----------------------------------------------------------------------
inst_show_target:
        pushad
        mov eax, [inst_slot]
        imul eax, ATA_DEV_RECSIZE
        lea edi, [ata_dev_table + eax]

        mov esi, msg_inst_dev_ser
        call serial_print
        mov eax, [inst_slot]
        call serial_print_dec
        mov al, ':'
        call serial_putchar
        mov al, ' '
        call serial_putchar

        ; VGA: "  [n] MODEL — NNNN MiB"
        mov al, ' '
        call vga_putchar
        mov al, ' '
        call vga_putchar
        mov al, '['
        call vga_putchar
        mov eax, [inst_slot]
        call vga_print_dec
        mov al, ']'
        call vga_putchar
        mov al, ' '
        call vga_putchar

        lea esi, [edi + ATA_DEV_MODEL]
        call vga_print
        call serial_print
        mov esi, msg_inst_dash
        call vga_print
        mov al, ' '
        call vga_putchar

        mov eax, [edi + ATA_DEV_CAP_LO]
        shr eax, 11                     ; sectors / 2048 = MiB
        call vga_print_dec
        call serial_print_dec
        mov esi, msg_inst_mib
        call vga_print
        mov al, 0x0A
        call vga_putchar
        call serial_putchar
        popad
        ret

;-----------------------------------------------------------------------
; inst_valid_slot - is EAX one of the enumerated target slots?
;   Out: CF clear and inst_slot set when valid, CF set otherwise
;-----------------------------------------------------------------------
inst_valid_slot:
        xor ecx, ecx
.ivs_loop:
        cmp ecx, [inst_count]
        jae .ivs_bad
        cmp eax, [inst_targets + ecx * 4]
        je .ivs_ok
        inc ecx
        jmp .ivs_loop
.ivs_ok:
        mov [inst_slot], eax
        clc
        ret
.ivs_bad:
        stc
        ret

;-----------------------------------------------------------------------
; inst_check_model - require inst_line to equal the target's model string
;   Out: CF clear when it matches (case-insensitive), CF set otherwise
;-----------------------------------------------------------------------
inst_check_model:
        pushad
        mov eax, [inst_slot]
        imul eax, ATA_DEV_RECSIZE
        lea edi, [ata_dev_table + eax]
        lea esi, [edi + ATA_DEV_MODEL]
        ; Copy the model, then trim trailing spaces (IDENTIFY pads with them).
        mov edi, inst_model
        mov ecx, 40
.icm_copy:
        lodsb
        test al, al
        jz .icm_trim
        stosb
        dec ecx
        jnz .icm_copy
.icm_trim:
        cmp edi, inst_model
        je .icm_trim_done
        cmp byte [edi - 1], 0x20
        jne .icm_trim_done
        dec edi
        jmp .icm_trim
.icm_trim_done:
        mov byte [edi], 0
        mov esi, inst_line
        mov edi, inst_model
        call inst_str_ci_eq
        jnc .icm_match
        mov esi, msg_inst_mismatch
        call vga_print
        popad
        stc
        ret
.icm_match:
        popad
        clc
        ret

;-----------------------------------------------------------------------
; inst_perform - the actual installation onto the selected disk
;   Out: CF set on failure
;-----------------------------------------------------------------------
inst_perform:
        pushad
        mov eax, [inst_slot]
        call inst_get_capacity
        cmp eax, INSTALL_MIN_SECTORS
        jb .ipf_small
        call inst_required_sectors
        jc .ipf_archive_bad
        cmp [inst_capacity], eax
        jb .ipf_small

        ; The bitmap can address at most HBFS_TOTAL_BLOCKS data blocks (the
        ; 2 GiB ceiling). A larger disk is formatted at that ceiling and the
        ; surplus is disclosed, not silently ignored.
        mov ecx, [inst_capacity]
        mov eax, HBFS_TOTAL_BLOCKS
        imul eax, HBFS_SECTORS_PER_BLK
        add eax, HBFS_DATA_START
        add eax, HBFS_SECTORS_PER_BLK - 1 ; ignore trailing partial block
        cmp ecx, eax
        jbe .ipf_within_ceiling
        mov esi, msg_inst_oversize
        call vga_print
        call serial_print
.ipf_within_ceiling:

        ; Select the target: everything the formatter and the archive walk
        ; write now goes to this disk. Flush the block cache first so no
        ; cached live-root block can be mistaken for a target block.
        call blk_cache_flush
        mov eax, [inst_slot]
        call ata_select_index
        jc .ipf_denied

        ; Invalidate any previous boot sector before formatting or writing
        ; loader components. The ATA write includes completion and flush.
        call inst_invalidate_bootsector
        jc .ipf_boot_fail

        ; Format with the geometry this disk can hold.
        mov eax, [inst_capacity]
        sub eax, HBFS_DATA_START
        shr eax, 3                      ; / HBFS_SECTORS_PER_BLK
        cmp eax, HBFS_TOTAL_BLOCKS
        jbe .ipf_blocks_ok
        mov eax, HBFS_TOTAL_BLOCKS
.ipf_blocks_ok:
        mov [hbfs_format_blocks], eax
        mov esi, wizard_format
        call vga_print
        call hbfs_format
        jc .ipf_format_fail

        ; Install the loader and kernel (sectors 1+) and the files first, then
        ; verify, and only then write the boot sector. The 0x55AA signature in
        ; sector 0 is what makes the disk bootable, so it is the last thing
        ; written - an interrupted install can never leave a disk that claims
        ; to boot into a filesystem it does not have.
        mov esi, wizard_boot
        call vga_print
        call inst_write_boot
        jc .ipf_boot_fail

        ; Create directories and install files one by one from the archive.
        mov esi, wizard_files
        call vga_print
        mov byte [live_install_progress], 1
        call live_populate
        mov byte [live_install_progress], 0
        jc .ipf_populate_fail

        ; Flush and verify the loader, kernel and filesystem.
        mov esi, wizard_verify
        call vga_print
        call hbfs_sync
        test eax, eax
        jnz .ipf_verify_fail
        cmp dword [hbfs_read_only], 0
        jne .ipf_verify_fail
        call inst_verify
        jc .ipf_verify_fail

        ; Mark bootable, and verify the mark itself.
        call inst_write_bootsector
        jc .ipf_boot_fail
        call inst_verify_bootsector
        jc .ipf_verify_fail
        mov esi, msg_inst_verified
        call vga_print
        call serial_print

        ; Restore the live root: the RAM volume was never touched, so a
        ; re-mount is enough to leave the shell exactly where it was.
        call inst_restore_live
        popad
        clc
        ret

.ipf_archive_bad:
        mov esi, msg_live_bad
        call vga_print
        call serial_print
        jmp .ipf_fail
.ipf_small:
        mov esi, msg_inst_small
        call vga_print
        call serial_print
        jmp .ipf_fail
.ipf_denied:
        mov esi, msg_inst_denied
        call vga_print
        call serial_print
        jmp .ipf_fail
.ipf_format_fail:
        mov esi, msg_inst_format_fail
        call vga_print
        call serial_print
        jmp .ipf_restore
.ipf_boot_fail:
        mov esi, msg_inst_boot_fail
        call vga_print
        call serial_print
        jmp .ipf_restore
.ipf_populate_fail:
        mov esi, msg_inst_populate_fail
        call vga_print
        call serial_print
        jmp .ipf_restore
.ipf_verify_fail:
        mov esi, msg_inst_verify_fail
        call vga_print
        call serial_print
.ipf_restore:
        call inst_restore_live
.ipf_fail:
        popad
        stc
        ret

; Compute the required sectors from the archive manifest before touching disk.
; File allocation rounds up to 4 KiB (at least one block); directories use
; fixed-size runs. Include the filesystem journal and front matter.
inst_required_sectors:
        push ebx
        push ecx
        push edx
        push esi
        push edi
        mov esi, [live_arc_base]
        cmp dword [esi], ARC_MAGIC
        jne .bad
        mov ecx, [esi+4]
        cmp ecx, 4096
        ja .bad
        mov edi, esi
        add edi, [live_arc_size]
        add esi, 12
        mov ebx, HBFS_JOURNAL_BLOCKS
.loop:
        test ecx, ecx
        jz .done
        lea edx, [esi+ARC_HDR]
        cmp edx, edi
        ja .bad
        cmp byte [esi+2], 0
        je .dir
        cmp byte [esi+2], 1
        jne .bad
        mov eax, [esi+ARC_OFF_SIZE]
        add eax, HBFS_BLOCK_SIZE-1
        jc .bad
        shr eax, 12
        test eax, eax
        jnz .add
        inc eax
        jmp .add
.dir:
        mov eax, HBFS_SUBDIR_BLOCKS
.add:
        add ebx, eax
        jc .bad
        cmp ebx, HBFS_TOTAL_BLOCKS
        ja .bad
        movzx eax, byte [esi]
        movzx edx, byte [esi+1]
        lea esi, [esi+eax+ARC_HDR+2]
        add esi, edx
        cmp esi, edi
        ja .bad
        dec ecx
        jmp .loop
.done:
        lea eax, [ebx*8+HBFS_DATA_START]
        clc
        jmp .out
.bad:
        stc
.out:
        pop edi
        pop esi
        pop edx
        pop ecx
        pop ebx
        ret

;-----------------------------------------------------------------------
;-----------------------------------------------------------------------
; inst_get_capacity - sectors of inst_slot into EAX and inst_capacity
;-----------------------------------------------------------------------
inst_get_capacity:
        mov eax, [inst_slot]
        imul eax, ATA_DEV_RECSIZE
        lea edi, [ata_dev_table + eax]
        mov eax, [edi + ATA_DEV_CAP_LO]
        mov [inst_capacity], eax
        ret

;-----------------------------------------------------------------------
; inst_write_boot - stage1 to sector 0, stage2 to 1..32, kernel to 33+
;   Out: CF set on failure
;-----------------------------------------------------------------------
inst_write_boot:
        pushad
        ; stage2 (exactly 16 KiB = 32 sectors) from /boot/stage2.bin into
        ; sectors 1..32.
        mov esi, inst_parent_boot
        mov edi, inst_name_stage2
        call inst_find_archive
        jc .iwb_no_file
        cmp ecx, 16384
        jne .iwb_no_file
        mov esi, edx                    ; EDX = stage2 data pointer
        mov eax, 1
        mov ecx, 32
        call ata_write_sectors
        jc .iwb_fail

        ; The kernel, installed as a file from /boot/kernel.bin. Its size
        ; must match the image this very machine booted, or the installed
        ; system would not be the one that is running.
        mov esi, inst_parent_boot
        mov edi, inst_name_kernel
        call inst_find_archive
        jc .iwb_no_file
        cmp ecx, [live_kernel_size]
        jne .iwb_mismatch
        mov [inst_kernel_src], edx
        mov [inst_kernel_len], ecx
        mov eax, 33
        mov ecx, [inst_kernel_len]
        add ecx, 511
        shr ecx, 9                      ; kernel sectors
        mov esi, edx
        call ata_write_sectors
        jc .iwb_fail
        popad
        clc
        ret
.iwb_no_file:
        mov esi, msg_inst_boot_file
        call vga_print
        call serial_print
        jmp .iwb_fail
.iwb_mismatch:
        mov esi, msg_inst_kern_mismatch
        call vga_print
        call serial_print
.iwb_fail:
        popad
        stc
        ret

;-----------------------------------------------------------------------
; Invalidate an existing boot sector and prove the write reached the disk.
; Only called after explicit confirmation and target/capacity checks.
inst_invalidate_bootsector:
        pushad
        mov edi, inst_verify_buf
        xor eax, eax
        mov ecx, 128
        cld
        rep stosd
        mov esi, inst_verify_buf
        xor eax, eax
        mov ecx, 1
        call ata_write_sectors
        jc .iib_fail
        xor eax, eax
        mov ecx, 1
        mov edi, inst_verify_buf
        call ata_read_sectors
        jc .iib_fail
        xor eax, eax
        mov edi, inst_verify_buf
        mov ecx, 128
        cld
        repe scasd
        jne .iib_fail
        popad
        clc
        ret
.iib_fail:
        popad
        stc
        ret

; EAX = first LBA, ESI = expected bytes, ECX = byte count.
; Compare exactly the source length, not padding beyond its final byte.
inst_verify_range:
        pushad
        test ecx, ecx
        jz .ivr_fail
        mov ebx, ecx
.ivr_next:
        ; Read up to eight sectors at once, keeping the final comparison
        ; bounded by the actual archive length.
        mov edx, 4096
        cmp ebx, edx
        cmovb edx, ebx
        lea ecx, [edx + 511]
        shr ecx, 9
        mov edi, inst_verify_buf
        call ata_read_sectors
        jc .ivr_fail
        add eax, ecx
        mov ecx, edx
        sub ebx, ecx
        mov edi, inst_verify_buf
        cld
        repe cmpsb
        jne .ivr_fail
        test ebx, ebx
        jnz .ivr_next
        popad
        clc
        ret
.ivr_fail:
        popad
        stc
        ret

;-----------------------------------------------------------------------
; inst_write_bootsector - write stage1 to sector 0, the last install step
;   Out: CF set on failure
;-----------------------------------------------------------------------
inst_write_bootsector:
        pushad
        mov esi, inst_parent_boot
        mov edi, inst_name_stage1
        call inst_find_archive
        jc .iwbs_no_file
        cmp ecx, 512
        jne .iwbs_no_file
        mov [inst_verify_src], edx
        mov esi, edx
        mov eax, 0
        mov ecx, 1
        call ata_write_sectors
        jc .iwbs_fail
        popad
        clc
        ret
.iwbs_no_file:
        mov esi, msg_inst_boot_file
        call vga_print
        call serial_print
.iwbs_fail:
        popad
        stc
        ret

;-----------------------------------------------------------------------
; inst_verify_bootsector - read sector 0 back: magic and byte round-trip
;   Out: CF set when anything does not match
;-----------------------------------------------------------------------
inst_verify_bootsector:
        pushad
        mov eax, 0
        mov ecx, 1
        mov edi, inst_verify_buf
        call ata_read_sectors
        jc .ivbs_fail
        cmp word [inst_verify_buf + 510], 0xAA55
        jne .ivbs_fail
        cmp dword [inst_verify_src], 0
        je .ivbs_fail
        cld
        mov ecx, 512
        mov esi, [inst_verify_src]
        mov edi, inst_verify_buf
        repe cmpsb
        jne .ivbs_fail
        popad
        clc
        ret
.ivbs_fail:
        mov esi, msg_inst_vf_magic
        call serial_print
        popad
        stc
        ret

;-----------------------------------------------------------------------
; inst_verify - read the loader and kernel back and compare
;   Out: CF set when anything does not match
;-----------------------------------------------------------------------
inst_verify:
        pushad
        ; Read all stage2 sectors and every kernel byte from the disk.
        mov esi, inst_parent_boot
        mov edi, inst_name_stage2
        call inst_find_archive
        jc .iv_fail_kernel
        cmp ecx, 16384
        jne .iv_fail_kernel
        mov esi, edx
        mov eax, 1
        call inst_verify_range
        jc .iv_fail_kernel

        mov esi, [inst_kernel_src]
        mov ecx, [inst_kernel_len]
        mov eax, 33
        call inst_verify_range
        jc .iv_fail_kernel

        ; The filesystem: hbfs_format already read the superblock back and
        ; checked its magic; re-reading the superblock here proves the mount
        ; data survived the writes that came after the format.
        mov eax, HBFS_SUPERBLOCK_LBA
        mov ecx, 1
        mov edi, inst_verify_buf
        call ata_read_sectors
        jc .iv_fail_fs
        cmp dword [inst_verify_buf], HBFS_MAGIC
        je .iv_fs_ok
        cmp dword [inst_verify_buf], HBFS4_MAGIC
        jne .iv_fail_fs
.iv_fs_ok:
        popad
        clc
        ret
.iv_fail_kernel:
        mov esi, msg_inst_vf_kernel
        call serial_print
        jmp .iv_fail
.iv_fail_fs:
        mov esi, msg_inst_vf_fs
        call serial_print
.iv_fail:
        popad
        stc
        ret

;-----------------------------------------------------------------------
; inst_restore_live - switch back to the RAM root and re-mount it
;-----------------------------------------------------------------------
inst_restore_live:
        pushad
        call blk_cache_flush
        mov dword [ata_cur_dev], ATA_RAM_SLOT
        call hbfs_init
        ; hbfs_init re-establishes the mount; point the cwd at the root again.
        mov dword [current_dir_lba], HBFS_ROOT_DIR_START
        mov dword [current_dir_sects], HBFS_ROOT_DIR_SECTS
        mov byte [current_dir_name], '/'
        mov byte [current_dir_name + 1], 0
        mov dword [dir_depth], 0
        popad
        ret

;-----------------------------------------------------------------------
; inst_find_archive - locate a file's data blob in the MVAR archive
;   In : ESI = parent path, EDI = basename
;   Out: EDX = data pointer, ECX = size, CF set when absent
;-----------------------------------------------------------------------
inst_find_archive:
        mov [.ifa_parent], esi
        mov [.ifa_name], edi
        mov esi, [live_arc_base]
        cmp dword [esi + 0], ARC_MAGIC
        jne .ifa_bad
        mov eax, [esi + 4]
        cmp eax, 4096
        ja .ifa_bad
        mov [.ifa_count], eax
        add esi, 12
.ifa_loop:
        cmp dword [.ifa_count], 0
        je .ifa_bad
        movzx eax, byte [esi + 0]       ; parent_len
        movzx ebx, byte [esi + 1]       ; name_len
        movzx ecx, byte [esi + 2]       ; type
        lea edi, [esi + ARC_HDR]        ; parent string
        lea ebp, [esi + ARC_HDR + eax + 1]  ; basename string
        cmp ecx, 1                      ; must be a file
        jne .ifa_next

        push esi
        mov esi, [.ifa_parent]
        call inst_str_eq
        pop esi
        jc .ifa_next
        push esi
        mov esi, [.ifa_name]
        mov edi, ebp
        call inst_str_eq
        pop esi
        jc .ifa_next

        ; Hit: the data blob sits at data_off from the archive start.
        mov edx, [esi + ARC_OFF_SIZE]
        mov ecx, [esi + ARC_OFF_DATA]
        add ecx, [live_arc_base]
        xchg ecx, edx                   ; EDX = data ptr, ECX = size
        clc
        ret
.ifa_next:
        movzx eax, byte [esi + 0]
        movzx ebx, byte [esi + 1]
        add eax, ebx
        lea esi, [esi + eax + ARC_HDR + 2]
        dec dword [.ifa_count]
        jmp .ifa_loop
.ifa_bad:
        stc
        ret
.ifa_parent: dd 0
.ifa_name:   dd 0
.ifa_count:  dd 0

;-----------------------------------------------------------------------
; inst_read_line - read a line from the console into EDI (max ECX bytes)
;   Handles backspace and Enter; echoes to VGA.
;-----------------------------------------------------------------------
inst_read_line:
        push esi
        mov esi, edi
        dec ecx                         ; reserve terminating NUL
        xor edx, edx                    ; length
.irl_loop:
        push ecx
        push edx
        push esi
        call kb_getchar
        pop esi
        pop edx
        pop ecx
        cmp al, 0x0D
        je .irl_done
        cmp al, 0x0A
        je .irl_done
        cmp al, 0x08                   ; backspace
        je .irl_back
        cmp al, 0x7F
        je .irl_back
        cmp al, ' '
        jb .irl_loop                   ; ignore other control bytes
        cmp edx, ecx
        jae .irl_loop
        mov [esi], al
        inc esi
        inc edx
        call vga_putchar
        jmp .irl_loop
.irl_back:
        test edx, edx
        jz .irl_loop
        dec esi
        dec edx
        ; Erase the char on screen.
        mov al, 0x08
        call vga_putchar
        mov al, ' '
        call vga_putchar
        mov al, 0x08
        call vga_putchar
        jmp .irl_loop
.irl_done:
        mov byte [esi], 0
        mov al, 0x0A
        call vga_putchar
        pop esi
        ret

;-----------------------------------------------------------------------
; inst_parse_dec - decimal string at ESI -> EAX; CF set on no digits
;-----------------------------------------------------------------------
inst_parse_dec:
        xor eax, eax
        xor ecx, ecx
.ipd_loop:
        movzx edx, byte [esi]
        cmp dl, '0'
        jb .ipd_done
        cmp dl, '9'
        ja .ipd_done
        inc ecx
        cmp eax, 3
        ja .ipd_bad
        imul eax, 10
        lea eax, [eax + edx - '0']
        inc esi
        jmp .ipd_loop
.ipd_done:
        test dl, dl
        jnz .ipd_bad
        test ecx, ecx
        jz .ipd_bad
        clc
        ret
.ipd_bad:
        stc
        ret

;-----------------------------------------------------------------------
; inst_str_eq - exact compare ESI and EDI
;   Out: CF clear on equality, CF set otherwise
;-----------------------------------------------------------------------
inst_str_eq:
        push esi
        push edi
.ise_loop:
        mov al, [esi]
        mov ah, [edi]
        cmp al, ah
        jne .ise_no
        test al, al
        jz .ise_yes
        inc esi
        inc edi
        jmp .ise_loop
.ise_no:
        pop edi
        pop esi
        stc
        ret
.ise_yes:
        pop edi
        pop esi
        clc
        ret

;-----------------------------------------------------------------------
; inst_str_ci_eq - case-insensitive compare ESI and EDI
;   Out: CF clear on equality, CF set otherwise
;-----------------------------------------------------------------------
inst_str_ci_eq:
        push esi
        push edi
.ice_loop:
        mov al, [esi]
        mov ah, [edi]
        cmp al, 'a'
        jb .ice_a
        cmp al, 'z'
        ja .ice_a
        sub al, 0x20
.ice_a:
        cmp ah, 'a'
        jb .ice_b
        cmp ah, 'z'
        ja .ice_b
        sub ah, 0x20
.ice_b:
        cmp al, ah
        jne .ice_no
        test al, al
        jz .ice_yes
        inc esi
        inc edi
        jmp .ice_loop
.ice_no:
        pop edi
        pop esi
        stc
        ret
.ice_yes:
        pop edi
        pop esi
        clc
        ret

;-----------------------------------------------------------------------
; data
;-----------------------------------------------------------------------
inst_count:    dd 0
inst_slot:     dd 0
inst_capacity: dd 0
inst_verify_src: dd 0
inst_kernel_src: dd 0
inst_kernel_len: dd 0
inst_targets:  dd 0, 0, 0, 0
inst_line:     times 48 db 0
inst_model:    times 40 db 0
inst_verify_buf: times 4096 db 0

inst_parent_boot: db "/boot", 0
inst_name_stage1: db "stage1.bin", 0
inst_name_stage2: db "stage2.bin", 0
inst_name_kernel: db "kernel.bin", 0

inst_choice: dd 0
inst_confirm_choice: db 0
wizard_title: db "                        MELLIVORA OS  |  INSTALLATION                          ",10,0
wizard_select: db "  Step 1 of 3 - Choose your installation disk",10,10,"  Select the disk you want to use.",10,10,0
wizard_nav: db 10,10,"  Up/Down: select    Enter: continue    Esc: cancel",10,0
wizard_confirm: db "  Step 2 of 3 - Review your choice",10,10,0
wizard_warning: db 10,"  WARNING: All existing data on the selected disk will be erased.",10,"  This cannot be undone.",10,10,0
wizard_back: db "  [ Go Back ]  ",0
wizard_erase: db "  [ Erase and Install ]  ",10,0
wizard_confirm_nav: db 10,"  Left/Right: select    Enter: accept    Esc: go back",10,0
wizard_progress: db "  Step 3 of 3 - Installing Mellivora OS",10,10,"  Please do not turn off your computer.",10,10,0
wizard_format: db "  Preparing and formatting destination disk...",10,0
wizard_boot: db "  Installing boot components...",10,0
wizard_files: db "  Copying system files...",10,0
wizard_verify: db "  Verifying installed system...",10,0

inst_finish_choice: db 0
wizard_finish_help: db 10,"  Mellivora OS is installed and verified.",10,10
        db "  Recommended: Shut down, remove the installer, then power on.",10
        db "  Virtual machine: eject or disconnect the ISO in your VM manager.",10
        db "  Physical PC: remove the installation CD or USB if used.",10,10
        db "  Restart only after removing the installation media.",10
        db "  If the CD menu returns, select 4: Boot from Hard Disk.",10,10,0
wizard_shutdown: db "  [ Shut Down ]  ",0
wizard_restart: db "  [ Restart ]  ",10,0
wizard_finish_nav: db 10,"  Left/Right: select    Enter: accept",10,0

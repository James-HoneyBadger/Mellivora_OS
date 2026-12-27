;=======================================================================
; ATA PIO DISK DRIVER - multi-device
;
; One driver for both IDE channels and both slots on each channel:
;
;   slot 0  primary master    (0x1F0 / 0x3F6)
;   slot 1  primary slave     (0x1F0 / 0x3F6)
;   slot 2  secondary master  (0x170 / 0x376)
;   slot 3  secondary slave   (0x170 / 0x376)
;
; Each slot is enumerated at boot into a device record (ata_dev_table) that
; carries its channel, slot, task-file port base, drive-select byte, capacity,
; logical sector size, LBA48 capability and model string. IDENTIFY tells ATA
; from ATAPI, so a CD-ROM on one channel is reported for what it is instead of
; being mistaken for a disk or hanging the boot.
;
; Every read and write goes through the *selected* device (ata_cur_dev), chosen
; once at boot by ata_select_boot. A write is never redirected to a different
; device: the selector is the only code that changes ata_cur_dev, and it runs
; once. Callers that address the disk use the same three-register ABI they
; always did; the device identity is the driver's state, not the caller's guess.
;
; PIO is the transport. The bus-master DMA path exists (atadma.inc) but is not
; wired into this data path, so a machine whose DMA is not qualified still
; stores and retrieves bytes through the same command registers.
;=======================================================================

; Device types
ATA_T_NONE      equ 0
ATA_T_ATA       equ 1
ATA_T_ATAPI     equ 2
ATA_T_UNKNOWN   equ 3
ATA_T_RAM       equ 4              ; live optical boot: a RAM-backed root volume

; Device record layout (one per IDE slot)
ATA_DEV_PRESENT equ 0              ; dd: 1 when the slot answers IDENTIFY
ATA_DEV_TYPE    equ 4              ; dd: ATA_T_*
ATA_DEV_PORT    equ 8              ; dd: DATA task-file base (0x1F0 / 0x170)
ATA_DEV_CTL     equ 12             ; dd: control register (0x3F6 / 0x376)
ATA_DEV_DRIVE   equ 16             ; dd: drive-select for IDENTIFY (0xA0 / 0xB0)
ATA_DEV_LBA     equ 20             ; dd: drive-select for LBA48 I/O (0xE0 / 0xF0)
ATA_DEV_CAP_LO  equ 24             ; dd: total sectors, low dword
ATA_DEV_CAP_HI  equ 28             ; dd: total sectors, high dword
ATA_DEV_SECSIZE equ 32             ; dd: logical sector size (bytes)
ATA_DEV_LBA48   equ 36             ; dd: 1 when the device reports LBA48
ATA_DEV_MODEL   equ 40             ; 40 bytes, byte-swapped model string
ATA_DEV_RECSIZE equ 80

ATA_DEV_SLOTS   equ 4
ATA_RAM_SLOT    equ 4              ; live optical boot: the RAM-backed root
                                   ; lives past the four real IDE slots, so the
                                   ; real device records survive for the native
                                   ; installer to enumerate.

;-----------------------------------------------------------------------
; ata_init - enumerate the four IDE slots, then pick the boot device
;-----------------------------------------------------------------------
ata_init:
%ifdef ATV1_CONTROLLED_INIT
        jmp ata_setup_live_device       ; never IDENTIFY physical drives
%endif
        pushad
        mov dword [ata_dev_count], 0
        mov dword [ata_cur_dev], -1
        mov byte [ata_present], 0
        mov dword [ata_total_sectors], 0
        mov dword [ata_total_sectors + 4], 0

        mov dword [.ai_index], 0
.ai_probe_loop:
        cmp dword [.ai_index], ATA_DEV_SLOTS
        jae .ai_probed
        mov eax, [.ai_index]
        imul eax, ATA_DEV_RECSIZE
        lea edi, [ata_dev_table + eax]
        mov eax, [.ai_index]
        call ata_fill_slot
        call ata_probe_device
        jc .ai_next
        inc dword [ata_dev_count]
.ai_next:
        inc dword [.ai_index]
        jmp .ai_probe_loop

.ai_probed:
        ; One COM1 line summarising the four slots - A=ATA, P=ATAPI, ?=unknown,
        ; -=none - so a headless test can see what was found and which device
        ; was picked without a display.
        mov esi, msg_ata_slots_ser
        call serial_print
        mov dword [.ai_index], 0
.ai_ser_loop:
        cmp dword [.ai_index], ATA_DEV_SLOTS
        jae .ai_ser_done
        mov eax, [.ai_index]
        imul eax, ATA_DEV_RECSIZE
        lea edi, [ata_dev_table + eax]
        cmp dword [edi + ATA_DEV_PRESENT], 0
        je .ai_ser_none
        cmp dword [edi + ATA_DEV_TYPE], ATA_T_ATA
        je .ai_ser_ata
        cmp dword [edi + ATA_DEV_TYPE], ATA_T_ATAPI
        je .ai_ser_atapi
        mov al, '?'
        jmp .ai_ser_put
.ai_ser_ata:
        mov al, 'A'
        jmp .ai_ser_put
.ai_ser_atapi:
        mov al, 'P'
        jmp .ai_ser_put
.ai_ser_none:
        mov al, '-'
.ai_ser_put:
        call serial_putchar
        inc dword [.ai_index]
        jmp .ai_ser_loop
.ai_ser_done:
        mov al, 0x0A
        call serial_putchar

        ; Report what is on each slot before the filesystem asks any of it.
        mov dword [.ai_index], 0
.ai_print_loop:
        cmp dword [.ai_index], ATA_DEV_SLOTS
        jae .ai_printed
        mov eax, [.ai_index]
        imul eax, ATA_DEV_RECSIZE
        lea edi, [ata_dev_table + eax]
        mov eax, [.ai_index]
        call ata_print_device
        inc dword [.ai_index]
        jmp .ai_print_loop

.ai_printed:
        ; A live optical boot has a RAM-backed root, not a disk: it must never
        ; enumerate or touch the real ATA devices. The boot selection below
        ; would otherwise fall back to a disk the user is only *looking at*.
        cmp dword [live_mode], 0
        je .ai_select
        call ata_setup_live_device
        popad
        ret
.ai_select:
        call ata_select_boot
        popad
        ret
.ai_index: dd 0

;-----------------------------------------------------------------------
; ata_setup_live_device - build and select the RAM-backed root volume
;
; Live optical boot: the "disk" is a RAM region the loader reserved and zeroed
; before the kernel started. The PORT field of the record carries the volume's
; physical base, which is what the raw read/write paths memcpy to and from.
; No real ATA device is touched in live mode.
;-----------------------------------------------------------------------
ata_setup_live_device:
        pushad
        ; The RAM root lives in its own slot, past the four real IDE records,
        ; so the real devices the boot probe found stay available for the
        ; native installer to list. ata_dev_count keeps its real-device value.
        mov eax, ATA_RAM_SLOT
        imul eax, ATA_DEV_RECSIZE
        lea edi, [ata_dev_table + eax]
        mov dword [edi + ATA_DEV_PRESENT], 1
        mov dword [edi + ATA_DEV_TYPE], ATA_T_RAM
        mov eax, [live_root_base]
        mov [edi + ATA_DEV_PORT], eax
        mov dword [edi + ATA_DEV_CTL], 0
        mov eax, [live_root_sects]
        mov [edi + ATA_DEV_CAP_LO], eax
        mov dword [edi + ATA_DEV_CAP_HI], 0
        mov dword [edi + ATA_DEV_SECSIZE], 512
        mov dword [edi + ATA_DEV_LBA48], 1
        mov dword [edi + ATA_DEV_DRIVE], 0
        mov dword [edi + ATA_DEV_LBA], 0

        lea edi, [edi + ATA_DEV_MODEL]
        mov esi, .model
        mov ecx, 40
.als_model:
        lodsb
        stosb
        test al, al
        jz .als_model_done
        dec ecx
        jnz .als_model
.als_model_done:

        mov dword [ata_cur_dev], ATA_RAM_SLOT
        mov byte [ata_present], 1
        mov eax, [live_root_sects]
        mov [ata_total_sectors], eax
        mov dword [ata_total_sectors + 4], 0

        mov esi, msg_live_root_ser
        call serial_print
        mov eax, [live_root_sects]
        call serial_print_dec
        mov al, 0x0A
        call serial_putchar

        mov esi, msg_ata_ok
        call vga_print
        mov eax, [live_root_sects]
        shr eax, 11
        call vga_print_dec
        mov esi, msg_mb
        call vga_print
        popad
        ret
.model: db "Mellivora live RAM", 0

;-----------------------------------------------------------------------
; ata_fill_slot - set the static fields of one device record from its index
;   In : EAX = slot index (0..3), EDI = record
;-----------------------------------------------------------------------
ata_fill_slot:
        push eax
        mov dword [edi + ATA_DEV_PRESENT], 0
        mov dword [edi + ATA_DEV_TYPE], ATA_T_NONE
        mov dword [edi + ATA_DEV_CAP_LO], 0
        mov dword [edi + ATA_DEV_CAP_HI], 0
        mov dword [edi + ATA_DEV_SECSIZE], 0
        mov dword [edi + ATA_DEV_LBA48], 0

        mov ecx, eax
        shr ecx, 1                   ; channel
        jz .afs_primary
        mov dword [edi + ATA_DEV_PORT], ATA_DATA_SEC
        mov dword [edi + ATA_DEV_CTL], ATA_CONTROL_SEC
        jmp .afs_channel_done
.afs_primary:
        mov dword [edi + ATA_DEV_PORT], ATA_DATA
        mov dword [edi + ATA_DEV_CTL], ATA_CONTROL
.afs_channel_done:

        mov dword [edi + ATA_DEV_DRIVE], 0xA0
        mov dword [edi + ATA_DEV_LBA], 0xE0
        test eax, 1                  ; slot
        jz .afs_done
        mov dword [edi + ATA_DEV_DRIVE], 0xB0
        mov dword [edi + ATA_DEV_LBA], 0xF0
.afs_done:
        pop eax
        ret

;-----------------------------------------------------------------------
; ata_probe_device - IDENTIFY one slot and fill the record
;   In : EDI = record (static fields already set by ata_fill_slot)
;   Out: CF=0 when the slot holds a usable ATA disk, CF=1 otherwise
;
; A slot that answers IDENTIFY as ATAPI (or something unknown) is still
; recorded as present, so the boot report can say what it is. Only a genuine
; ATA disk returns CF=0 and counts toward ata_dev_count.
;-----------------------------------------------------------------------
ata_probe_device:
        pushad
        mov [.apd_rec], edi
        mov ebx, [edi + ATA_DEV_PORT]

        ; Select the drive this slot is.
        mov dx, bx
        add dx, ATA_OFF_DRIVE
        mov al, [edi + ATA_DEV_DRIVE]
        out dx, al

        mov ecx, 4
.apd_settle:
        mov dx, bx
        add dx, ATA_OFF_CMD
        in al, dx
        loop .apd_settle

        ; Clear the task-file registers before IDENTIFY.
        mov dx, bx
        add dx, ATA_OFF_SECCOUNT
        xor al, al
        out dx, al
        inc dx                      ; LBA_LO
        out dx, al
        inc dx                      ; LBA_MID
        out dx, al
        inc dx                      ; LBA_HI
        out dx, al

        mov dx, bx
        add dx, ATA_OFF_CMD
        mov al, ATA_CMD_IDENTIFY
        out dx, al

        ; A floating bus reads 0xFF, a missing device reads 0. Both mean none.
        in al, dx
        test al, al
        jz .apd_none

        call ata_wait_ready_dev
        jc .apd_none

        ; Signature: LBA_MID / LBA_HI after IDENTIFY name the device class.
        mov dx, bx
        add dx, ATA_OFF_LBA_MID
        in al, dx
        mov [.apd_mid], al
        inc dx                      ; LBA_HI
        in al, dx
        mov [.apd_hi], al

        cmp byte [.apd_mid], 0x14
        jne .apd_not_atapi
        cmp byte [.apd_hi], 0xEB
        je .apd_atapi
.apd_not_atapi:
        cmp byte [.apd_mid], 0
        jne .apd_unknown
        cmp byte [.apd_hi], 0
        jne .apd_unknown

        ; ATA: wait for the identify data with a bounded poll.
        mov ecx, 0x100000
.apd_drq:
        mov dx, bx
        add dx, ATA_OFF_CMD
        in al, dx
        test al, ATA_SR_ERR
        jnz .apd_unknown
        test al, ATA_SR_DRQ
        jnz .apd_have_drq
        loop .apd_drq
        jmp .apd_unknown

.apd_have_drq:
        mov edi, ata_identify_buf
        mov ecx, 256
        mov dx, bx                  ; DATA = base + 0
        rep insw

        mov edi, [.apd_rec]
        mov dword [edi + ATA_DEV_PRESENT], 1
        mov dword [edi + ATA_DEV_TYPE], ATA_T_ATA

        ; Capacity: LBA48 words 100-103 first, LBA28 words 60-61 as fallback.
        mov eax, [ata_identify_buf + 200]
        mov edx, [ata_identify_buf + 204]
        test eax, eax
        jnz .apd_have_cap
        test edx, edx
        jnz .apd_have_cap
        mov eax, [ata_identify_buf + 120]
        xor edx, edx
.apd_have_cap:
        mov [edi + ATA_DEV_CAP_LO], eax
        mov [edi + ATA_DEV_CAP_HI], edx

        ; Logical sector size (words 117-118). Below 512 is treated as 512:
        ; this kernel addresses sectors of that size everywhere.
        mov eax, [ata_identify_buf + 234]
        cmp eax, 512
        jae .apd_have_ss
        mov eax, 512
.apd_have_ss:
        mov [edi + ATA_DEV_SECSIZE], eax

        ; LBA48: word 83 bit 10 or word 86 bit 10.
        mov eax, [ata_identify_buf + 166]
        mov ecx, [ata_identify_buf + 172]
        and eax, (1 << 10)
        and ecx, (1 << 10)
        or eax, ecx
        xor ecx, ecx
        test eax, eax
        jz .apd_no_lba48
        mov ecx, 1
.apd_no_lba48:
        mov [edi + ATA_DEV_LBA48], ecx

        ; Model string: words 27-46, byte-swapped, NUL-terminated in place.
        lea esi, [ata_identify_buf + 54]
        lea edi, [edi + ATA_DEV_MODEL]
        mov ecx, 20
.apd_model:
        lodsw
        xchg al, ah
        stosw
        loop .apd_model
        dec edi
        mov byte [edi], 0

        popad
        clc
        ret

.apd_atapi:
        mov edi, [.apd_rec]
        mov dword [edi + ATA_DEV_PRESENT], 1
        mov dword [edi + ATA_DEV_TYPE], ATA_T_ATAPI
        popad
        stc
        ret

.apd_unknown:
        mov edi, [.apd_rec]
        mov dword [edi + ATA_DEV_PRESENT], 1
        mov dword [edi + ATA_DEV_TYPE], ATA_T_UNKNOWN
        popad
        stc
        ret

.apd_none:
        mov edi, [.apd_rec]
        mov dword [edi + ATA_DEV_PRESENT], 0
        mov dword [edi + ATA_DEV_TYPE], ATA_T_NONE
        popad
        stc
        ret

.apd_rec: dd 0
.apd_mid: db 0
.apd_hi:  db 0

;-----------------------------------------------------------------------
; ata_print_device - one report line for one slot
;   In : EAX = slot index (0..3), EDI = record
;-----------------------------------------------------------------------
ata_print_device:
        pushad
        mov [.apdx_rec], edi
        mov [.apdx_index], eax

        mov eax, [.apdx_index]
        shr eax, 1
        jz .apdx_pri
        mov esi, msg_ata_sec
        call vga_print
        jmp .apdx_chan
.apdx_pri:
        mov esi, msg_ata_pri
        call vga_print
.apdx_chan:
        mov eax, [.apdx_index]
        test eax, 1
        jz .apdx_m
        mov esi, msg_ata_slave
        call vga_print
        jmp .apdx_slot
.apdx_m:
        mov esi, msg_ata_master
        call vga_print
.apdx_slot:
        mov edi, [.apdx_rec]
        cmp dword [edi + ATA_DEV_PRESENT], 0
        je .apdx_none
        cmp dword [edi + ATA_DEV_TYPE], ATA_T_ATA
        je .apdx_ata
        cmp dword [edi + ATA_DEV_TYPE], ATA_T_ATAPI
        je .apdx_atapi
        mov esi, msg_ata_type_unknown
        call vga_print
        jmp .apdx_nl
.apdx_ata:
        mov esi, msg_ata_type_ata
        call vga_print
        mov esi, msg_ata_comma
        call vga_print
        cmp dword [edi + ATA_DEV_CAP_HI], 0
        jne .apdx_big
        mov eax, [edi + ATA_DEV_CAP_LO]
        shr eax, 11
        call vga_print_dec
        mov esi, msg_mb
        call vga_print
        popad
        ret
.apdx_big:
        mov esi, msg_ata_big
        call vga_print
        mov esi, msg_mb
        call vga_print
        popad
        ret
.apdx_atapi:
        mov esi, msg_ata_type_atapi
        call vga_print
        jmp .apdx_nl
.apdx_none:
        mov esi, msg_ata_dev_none
        call vga_print
        popad
        ret
.apdx_nl:
        mov al, 0x0A
        call vga_putchar
        popad
        ret
.apdx_rec: dd 0
.apdx_index: dd 0

;-----------------------------------------------------------------------
; ata_select_boot - choose the device the filesystem lives on
;
; Policy:
;   * among the ATA disks that answer with a valid HBFS superblock at the
;     fixed superblock LBA, exactly one wins;
;   * no filesystem anywhere falls back to the first ATA disk found, so a
;     blank disk can still be formatted;
;   * two or more disks that both claim a filesystem is an ambiguous selection
;     and nothing is mounted: guessing would be writing to the wrong disk.
;-----------------------------------------------------------------------
ata_select_boot:
        pushad
        mov dword [.asb_matches], 0
        mov dword [.asb_first], -1
        mov dword [.asb_first_ata], -1
        mov dword [.asb_index], 0

.asb_scan:
        cmp dword [.asb_index], ATA_DEV_SLOTS
        jae .asb_decide
        mov eax, [.asb_index]
        imul eax, ATA_DEV_RECSIZE
        lea edi, [ata_dev_table + eax]
        cmp dword [edi + ATA_DEV_PRESENT], 0
        je .asb_next
        cmp dword [edi + ATA_DEV_TYPE], ATA_T_ATA
        jne .asb_next

        cmp dword [.asb_first_ata], -1
        jne .asb_have_ata
        mov eax, [.asb_index]
        mov [.asb_first_ata], eax
.asb_have_ata:

        ; Read one sector at the superblock LBA from this device. The bounds
        ; check in ata_read_sectors rejects a device too small to hold it, and
        ; a read error here means "not the boot volume", never "use another".
        mov eax, [.asb_index]
        mov [ata_cur_dev], eax
        mov eax, HBFS_SUPERBLOCK_LBA
        mov ecx, 1
        mov edi, ata_scratch_buf
        call ata_read_sectors
        jc .asb_next

        mov eax, [ata_scratch_buf]
        cmp eax, HBFS_MAGIC
        je .asb_hit
        cmp eax, HBFS4_MAGIC
        je .asb_hit
        cmp eax, VOL_MAGIC_V5
        je .asb_hit
        jmp .asb_next

.asb_hit:
        inc dword [.asb_matches]
        cmp dword [.asb_first], -1
        jne .asb_next
        mov eax, [.asb_index]
        mov [.asb_first], eax
.asb_next:
        inc dword [.asb_index]
        jmp .asb_scan

.asb_decide:
        mov eax, [.asb_matches]
        cmp eax, 1
        jne .asb_not_one
        mov eax, [.asb_first]
        call ata_select_index
        jmp .asb_out
.asb_not_one:
        cmp eax, 0
        jne .asb_ambiguous
        mov eax, [.asb_first_ata]
        cmp eax, -1
        je .asb_none
        call ata_select_index
        jmp .asb_out
.asb_ambiguous:
        mov byte [ata_present], 0
        mov dword [ata_cur_dev], -1
        mov dword [ata_total_sectors], 0
        mov dword [ata_total_sectors + 4], 0
        mov esi, msg_ata_amb_ser
        call serial_print
        mov esi, msg_ata_ambiguous
        call vga_print
        jmp .asb_out
.asb_none:
        mov byte [ata_present], 0
        mov dword [ata_cur_dev], -1
        mov dword [ata_total_sectors], 0
        mov dword [ata_total_sectors + 4], 0
        mov esi, msg_ata_none_ser
        call serial_print
        mov esi, msg_ata_none
        call vga_print
.asb_out:
        popad
        ret
.asb_matches:   dd 0
.asb_first:     dd 0
.asb_first_ata: dd 0
.asb_index:     dd 0

;-----------------------------------------------------------------------
; ata_select_index - make one ATA disk the current device
;   In : EAX = slot index
;   Out: CF=1 when the index does not name a usable ATA disk
;-----------------------------------------------------------------------
ata_select_index:
        pushad
        mov ecx, [esp + 28]             ; caller EAX = index
        cmp ecx, ATA_DEV_SLOTS
        jae .asi_bad
        mov eax, ecx
        imul eax, ATA_DEV_RECSIZE
        lea edi, [ata_dev_table + eax]
        cmp dword [edi + ATA_DEV_PRESENT], 0
        je .asi_bad
        cmp dword [edi + ATA_DEV_TYPE], ATA_T_ATA
        jne .asi_bad

        mov [ata_cur_dev], ecx
        mov byte [ata_present], 1
        mov eax, [edi + ATA_DEV_CAP_LO]
        mov edx, [edi + ATA_DEV_CAP_HI]
        mov [ata_total_sectors], eax
        mov [ata_total_sectors + 4], edx

        mov esi, msg_ata_sel_ser
        call serial_print
        mov eax, ecx
        call serial_print_dec
        mov al, 0x0A
        call serial_putchar

        mov esi, msg_ata_ok
        call vga_print
        mov eax, [edi + ATA_DEV_CAP_LO]
        shr eax, 11
        call vga_print_dec
        mov esi, msg_mb
        call vga_print

        popad
        clc
        ret
.asi_bad:
        popad
        stc
        ret

;-----------------------------------------------------------------------
; ata_wait_ready_dev - wait for BSY to clear on the device at EBX
;   In : EBX = DATA task-file base
;   Out: CF=1 on timeout, CF=0 ready (AL = status)
;-----------------------------------------------------------------------
ata_wait_ready_dev:
        push ecx
        mov ecx, 0x100000
.loop:
        mov dx, bx
        add dx, ATA_OFF_CMD
        in al, dx
        test al, ATA_SR_BSY
        jz .ready
        loop .loop
        stc
        pop ecx
        ret
.ready:
        clc
        pop ecx
        ret

;-----------------------------------------------------------------------
; ata_wait_drq - wait for the next PIO data phase, not merely !BSY.
;   In: EBX = task-file base, EDX = selected device control port
;   Out: CF set on timeout or device error; clear only for !BSY and DRQ.
; Four alternate-status reads allow status to settle after a command or
; the preceding sector. ERR and DF are meaningful once BSY has cleared.
;-----------------------------------------------------------------------
ata_wait_drq:
        push ecx
        push edx
        in al, dx
        in al, dx
        in al, dx
        in al, dx
        mov ecx, 0x100000
.poll:
        mov dx, bx
        add dx, ATA_OFF_CMD
        in al, dx
        test al, ATA_SR_BSY
        jnz .again
        test al, ATA_SR_ERR | 0x20
        jnz .failed
        test al, ATA_SR_DRQ
        jnz .ready
.again:
        loop .poll
.failed:
        pop edx
        pop ecx
        stc
        ret
.ready:
        pop edx
        pop ecx
        clc
        ret

;-----------------------------------------------------------------------
; ata_wait_complete - wait for a write data phase or flush to finish
;   In : EBX = DATA task-file base, EDX = control-register base
;   Out: CF=1 on timeout or device error, CF=0 when the command completed
;
; Four alternate-status reads provide the ATA post-command/data delay without
; acknowledging a pending interrupt. ERR/DF are valid once BSY is clear, and
; DRQ must already be dropped: a data phase that never finished must not be
; mistaken for a durable write.
;-----------------------------------------------------------------------
ata_wait_complete:
        push ecx
        push edx
        mov ecx, [esp]              ; caller EDX = control-register base
        mov dx, cx
        in al, dx
        in al, dx
        in al, dx
        in al, dx
        mov ecx, 0x100000
.poll:
        mov dx, bx
        add dx, ATA_OFF_CMD
        in al, dx
        test al, ATA_SR_BSY
        jnz .again
        test al, ATA_SR_ERR | 0x20
        jnz .failed
        test al, ATA_SR_DRQ
        jz .complete
.again:
        loop .poll
.failed:
        pop edx
        pop ecx
        stc
        ret
.complete:
        pop edx
        pop ecx
        clc
        ret

;-----------------------------------------------------------------------
; ata_read_sectors_raw - read from the selected device, no retry
;   In : EAX = LBA (32-bit), ECX = sector count (1-256), EDI = destination
;   Out: CF set on error
;-----------------------------------------------------------------------
ata_read_sectors_raw:
        pushad
%ifdef ATV1_CONTROLLED_INIT
        cmp dword [ata_cur_dev], ATA_RAM_SLOT
        jne .error_none
        cmp dword [ata_dev_table + ATA_RAM_SLOT * ATA_DEV_RECSIZE + ATA_DEV_TYPE], ATA_T_RAM
        jne .error_none
        mov eax, [BOOTINFO_ROOT_BASE]
        cmp [ata_dev_table + ATA_RAM_SLOT * ATA_DEV_RECSIZE + ATA_DEV_PORT], eax
        jne .error_none
        cmp dword [ata_dev_table + ATA_RAM_SLOT * ATA_DEV_RECSIZE + ATA_DEV_CAP_LO], 65536
        jne .error_none
        cmp dword [ata_dev_table + ATA_RAM_SLOT * ATA_DEV_RECSIZE + ATA_DEV_CAP_HI], 0
        jne .error_none
        ; Also guard raw callers: LBA + count must stay within 32 MiB.
        mov eax, [esp + 28]
        mov ecx, [esp + 24]
        test ecx, ecx
        jz .error_none
        add eax, ecx
        jc .error_none
        cmp eax, 65536
        ja .error_none
%endif
        mov eax, [ata_cur_dev]
        cmp eax, -1
        je .error_none
        imul eax, ATA_DEV_RECSIZE
        lea edi, [ata_dev_table + eax]
        mov [.arl_dev], edi
        mov ebx, [edi + ATA_DEV_PORT]

        mov eax, [esp + 28]            ; caller EAX = LBA
        mov ecx, [esp + 24]            ; caller ECX = count
        mov [.arl_lba], eax
        mov [.arl_cnt], ecx
        mov eax, [esp + 0]             ; caller EDI = destination
        mov [.arl_dst], eax

        ; A live optical boot serves the root from RAM: the port field of the
        ; record holds the volume's physical base, and a read is one memcpy.
        cmp dword [edi + ATA_DEV_TYPE], ATA_T_RAM
        jne .arl_not_ram
        mov esi, [.arl_lba]
        shl esi, 9                     ; LBA * 512 bytes
        add esi, [edi + ATA_DEV_PORT]
        mov edi, [.arl_dst]
        mov ecx, [.arl_cnt]
        shl ecx, 7                     ; sectors * 128 dwords
        cld
        rep movsd
        popad
        clc
        ret
.arl_not_ram:

        ; Select drive (LBA mode) and wait for it.
        mov dx, bx
        add dx, ATA_OFF_DRIVE
        mov al, [edi + ATA_DEV_LBA]
        out dx, al
        call ata_wait_ready_dev
        jc .error_setup

        ; LBA48 high bytes: sector-count high, LBA byte 3, bytes 4-5 = 0.
        mov eax, [.arl_cnt]
        mov dx, bx
        add dx, ATA_OFF_SECCOUNT
        mov al, ah
        out dx, al

        mov eax, [.arl_lba]
        mov ecx, eax
        shr ecx, 24
        mov dx, bx
        add dx, ATA_OFF_LBA_LO
        mov al, cl
        out dx, al
        xor al, al
        add dx, 1                    ; LBA_MID
        out dx, al
        add dx, 1                    ; LBA_HI
        out dx, al

        ; Low bytes: sector-count low, LBA bytes 0-2.
        mov eax, [.arl_cnt]
        mov dx, bx
        add dx, ATA_OFF_SECCOUNT
        out dx, al

        mov eax, [.arl_lba]
        mov dx, bx
        add dx, ATA_OFF_LBA_LO
        out dx, al
        shr eax, 8
        add dx, 1                    ; LBA_MID
        out dx, al
        shr eax, 8
        add dx, 1                    ; LBA_HI
        out dx, al

        ; READ SECTORS EXT.
        mov dx, bx
        add dx, ATA_OFF_CMD
        mov al, ATA_CMD_READ
        out dx, al

        mov ecx, [.arl_cnt]
        mov edi, [.arl_dst]
.read_loop:
        push ecx
        mov edx, [.arl_dev]
        mov edx, [edx + ATA_DEV_CTL]
        call ata_wait_drq
        jc .error

        cld
        mov ecx, 256
        mov dx, bx                  ; DATA = base + 0
        rep insw

        pop ecx
        loop .read_loop

        popad
        clc
        ret

.error:
        pop ecx
        popad
        stc
        ret

.error_setup:
        popad
        stc
        ret

.error_none:
        popad
        stc
        ret

.arl_dev: dd 0
.arl_lba: dd 0
.arl_cnt: dd 0
.arl_dst: dd 0

;-----------------------------------------------------------------------
; ata_write_sectors_raw - write to the selected device, no retry
;   In : EAX = LBA (32-bit), ECX = sector count, ESI = source
;   Out: CF set on error
;-----------------------------------------------------------------------
ata_write_sectors_raw:
        pushad
%ifdef ATV1_CONTROLLED_INIT
        cmp dword [ata_cur_dev], ATA_RAM_SLOT
        jne .werror_none
        cmp dword [ata_dev_table + ATA_RAM_SLOT * ATA_DEV_RECSIZE + ATA_DEV_TYPE], ATA_T_RAM
        jne .werror_none
        mov eax, [BOOTINFO_ROOT_BASE]
        cmp [ata_dev_table + ATA_RAM_SLOT * ATA_DEV_RECSIZE + ATA_DEV_PORT], eax
        jne .werror_none
        cmp dword [ata_dev_table + ATA_RAM_SLOT * ATA_DEV_RECSIZE + ATA_DEV_CAP_LO], 65536
        jne .werror_none
        cmp dword [ata_dev_table + ATA_RAM_SLOT * ATA_DEV_RECSIZE + ATA_DEV_CAP_HI], 0
        jne .werror_none
        ; Also guard raw callers: LBA + count must stay within 32 MiB.
        mov eax, [esp + 28]
        mov ecx, [esp + 24]
        test ecx, ecx
        jz .werror_none
        add eax, ecx
        jc .werror_none
        cmp eax, 65536
        ja .werror_none
%endif
        mov eax, [ata_cur_dev]
        cmp eax, -1
        je .werror_none
        imul eax, ATA_DEV_RECSIZE
        lea edi, [ata_dev_table + eax]
        mov [.awl_dev], edi
        mov ebx, [edi + ATA_DEV_PORT]

        mov eax, [esp + 28]            ; caller EAX = LBA
        mov ecx, [esp + 24]            ; caller ECX = count
        mov [.awl_lba], eax
        mov [.awl_cnt], ecx
        mov eax, [esp + 4]             ; caller ESI = source (PUSHAD layout)
        mov [.awl_src], eax

        ; RAM-backed root: the port field holds the volume base; a write is
        ; one memcpy followed by nothing (there is no device cache to flush).
        cmp dword [edi + ATA_DEV_TYPE], ATA_T_RAM
        jne .awl_not_ram
        mov edi, [.awl_lba]
        shl edi, 9                     ; LBA * 512 bytes
        mov eax, [.awl_dev]
        add edi, [eax + ATA_DEV_PORT]  ; + RAM base
        mov esi, [.awl_src]
        mov ecx, [.awl_cnt]
        shl ecx, 7
        cld
        rep movsd
        popad
        clc
        ret
.awl_not_ram:

        ; Select drive and wait.
        mov dx, bx
        add dx, ATA_OFF_DRIVE
        mov al, [edi + ATA_DEV_LBA]
        out dx, al
        call ata_wait_ready_dev
        jc .werror_setup

        mov eax, [.awl_cnt]
        mov dx, bx
        add dx, ATA_OFF_SECCOUNT
        mov al, ah
        out dx, al

        mov eax, [.awl_lba]
        mov ecx, eax
        shr ecx, 24
        mov dx, bx
        add dx, ATA_OFF_LBA_LO
        mov al, cl
        out dx, al
        xor al, al
        add dx, 1
        out dx, al
        add dx, 1
        out dx, al

        mov eax, [.awl_cnt]
        mov dx, bx
        add dx, ATA_OFF_SECCOUNT
        out dx, al

        mov eax, [.awl_lba]
        mov dx, bx
        add dx, ATA_OFF_LBA_LO
        out dx, al
        shr eax, 8
        add dx, 1
        out dx, al
        shr eax, 8
        add dx, 1
        out dx, al

        ; WRITE SECTORS EXT.
        mov dx, bx
        add dx, ATA_OFF_CMD
        mov al, ATA_CMD_WRITE
        out dx, al

        mov ecx, [.awl_cnt]
        mov esi, [.awl_src]
.write_loop:
        push ecx
        mov edx, [.awl_dev]
        mov edx, [edx + ATA_DEV_CTL]
        call ata_wait_drq
        jc .werror

        cld
        mov ecx, 256
        mov dx, bx
        rep outsw

        pop ecx
        loop .write_loop

        ; Finish the final data phase before issuing another command.
        ; Journal callers rely on successful writes being durable: neither
        ; a failed data command nor a failed flush may report success. Both
        ; waits run on the selected device's own task/control ports.
        mov edi, [.awl_dev]
        mov ebx, [edi + ATA_DEV_PORT]
        mov edx, [edi + ATA_DEV_CTL]
        call ata_wait_complete
        jc .werror_complete
        mov dx, bx
        add dx, ATA_OFF_CMD
        mov al, ATA_CMD_FLUSH
        out dx, al
        mov edi, [.awl_dev]
        mov ebx, [edi + ATA_DEV_PORT]
        mov edx, [edi + ATA_DEV_CTL]
        call ata_wait_complete
        jc .werror_complete

        popad
        clc
        ret

.werror:
        pop ecx
.werror_complete:
        popad
        stc
        ret

.werror_setup:
        popad
        stc
        ret

.werror_none:
        popad
        stc
        ret

.awl_dev: dd 0
.awl_lba: dd 0
.awl_cnt: dd 0
.awl_src: dd 0

;-----------------------------------------------------------------------
; ATA retry wrappers - up to 3 attempts with a soft reset between them.
; Same ABI as the raw functions; bounds-checked against the selected
; device's capacity, so a caller that addresses past the disk fails fast
; instead of issuing a command the controller cannot satisfy.
;-----------------------------------------------------------------------

; ata_read_sectors: EAX=LBA, ECX=count, EDI=dest, CF on error
ata_read_sectors:
        pushad
%ifdef ATV1_CONTROLLED_INIT
        cmp dword [ata_cur_dev], ATA_RAM_SLOT
        jne .ars_oob
        cmp dword [ata_dev_table + ATA_RAM_SLOT * ATA_DEV_RECSIZE + ATA_DEV_TYPE], ATA_T_RAM
        jne .ars_oob
        mov eax, [BOOTINFO_ROOT_BASE]
        cmp [ata_dev_table + ATA_RAM_SLOT * ATA_DEV_RECSIZE + ATA_DEV_PORT], eax
        jne .ars_oob
        cmp dword [ata_dev_table + ATA_RAM_SLOT * ATA_DEV_RECSIZE + ATA_DEV_CAP_LO], 65536
        jne .ars_oob
        cmp dword [ata_dev_table + ATA_RAM_SLOT * ATA_DEV_RECSIZE + ATA_DEV_CAP_HI], 0
        jne .ars_oob
%endif
        mov eax, [ata_cur_dev]
        cmp eax, -1
        je .ars_oob
        imul eax, ATA_DEV_RECSIZE
        lea edi, [ata_dev_table + eax]
        mov [.ars_dev], edi

        mov eax, [esp + 28]            ; LBA
        mov ecx, [esp + 24]            ; count
        test ecx, ecx
        jz .ars_oob
        cmp ecx, 0x7FFFFF              ; count * 512 must fit in 32 bits
        ja .ars_oob
        cmp dword [edi + ATA_DEV_TYPE], ATA_T_RAM
        je .ars_count_ok
        cmp ecx, 0xFFFF                ; nonzero LBA48 task-file count
        ja .ars_oob
.ars_count_ok:
        mov edx, ecx
        shl edx, 9
        add edx, [esp + 0]             ; caller buffer end, exclusive
        jc .ars_oob
        mov [.ars_lba], eax
        mov [.ars_cnt], ecx
        cmp dword [edi + ATA_DEV_CAP_HI], 0
        jne .ars_large
        cmp eax, [edi + ATA_DEV_CAP_LO]
        jae .ars_oob
        add eax, ecx
        jc .ars_oob
        cmp eax, [edi + ATA_DEV_CAP_LO]
        ja .ars_oob
        jmp .ars_range_ok
.ars_large:
        add eax, ecx
        jc .ars_oob
.ars_range_ok:
        mov eax, [esp + 0]             ; caller EDI = destination
        mov [.ars_dst], eax

        mov dword [.ars_tries], 3
.ars_loop:
        mov eax, [.ars_lba]
        mov ecx, [.ars_cnt]
        mov edi, [.ars_dst]
        call ata_read_sectors_raw
        jnc .ars_ok
%ifdef ATV1_CONTROLLED_INIT
        jmp .ars_oob                    ; never send reset to a physical port
%endif
        ; Soft reset the selected device and try again.
        mov edi, [.ars_dev]
        mov dx, [edi + ATA_DEV_CTL]
        mov al, 0x04                 ; SRST
        out dx, al
        mov ecx, 5000
.ars_delay:
        loop .ars_delay
        xor al, al
        out dx, al
        mov ebx, [edi + ATA_DEV_PORT]
        call ata_wait_ready_dev
        dec dword [.ars_tries]
        jnz .ars_loop

        mov esi, msg_ata_read_err
        call vga_print
        popad
        stc
        ret
.ars_ok:
        popad
        clc
        ret
.ars_oob:
        popad
        stc
        ret
.ars_dev:   dd 0
.ars_lba:   dd 0
.ars_cnt:   dd 0
.ars_dst:   dd 0
.ars_tries: dd 0

; ata_write_sectors: EAX=LBA, ECX=count, ESI=src, CF on error
ata_write_sectors:
        call fi_io_gate
        jc .aws_injected
        pushad
%ifdef ATV1_CONTROLLED_INIT
        cmp dword [ata_cur_dev], ATA_RAM_SLOT
        jne .aws_oob
        cmp dword [ata_dev_table + ATA_RAM_SLOT * ATA_DEV_RECSIZE + ATA_DEV_TYPE], ATA_T_RAM
        jne .aws_oob
        mov eax, [BOOTINFO_ROOT_BASE]
        cmp [ata_dev_table + ATA_RAM_SLOT * ATA_DEV_RECSIZE + ATA_DEV_PORT], eax
        jne .aws_oob
        cmp dword [ata_dev_table + ATA_RAM_SLOT * ATA_DEV_RECSIZE + ATA_DEV_CAP_LO], 65536
        jne .aws_oob
        cmp dword [ata_dev_table + ATA_RAM_SLOT * ATA_DEV_RECSIZE + ATA_DEV_CAP_HI], 0
        jne .aws_oob
%endif
        mov eax, [ata_cur_dev]
        cmp eax, -1
        je .aws_oob
        imul eax, ATA_DEV_RECSIZE
        lea edi, [ata_dev_table + eax]
        mov [.aws_dev], edi

        mov eax, [esp + 28]            ; LBA
        mov ecx, [esp + 24]            ; count
        test ecx, ecx
        jz .aws_oob
        cmp ecx, 0x7FFFFF              ; count * 512 must fit in 32 bits
        ja .aws_oob
        cmp dword [edi + ATA_DEV_TYPE], ATA_T_RAM
        je .aws_count_ok
        cmp ecx, 0xFFFF                ; nonzero LBA48 task-file count
        ja .aws_oob
.aws_count_ok:
        mov edx, ecx
        shl edx, 9
        add edx, [esp + 4]             ; caller buffer end, exclusive
        jc .aws_oob
        mov [.aws_lba], eax
        mov [.aws_cnt], ecx
        cmp dword [edi + ATA_DEV_CAP_HI], 0
        jne .aws_large
        cmp eax, [edi + ATA_DEV_CAP_LO]
        jae .aws_oob
        add eax, ecx
        jc .aws_oob
        cmp eax, [edi + ATA_DEV_CAP_LO]
        ja .aws_oob
        jmp .aws_range_ok
.aws_large:
        add eax, ecx
        jc .aws_oob
.aws_range_ok:
        mov eax, [esp + 4]             ; caller ESI = source
        mov [.aws_src], eax

        mov dword [.aws_tries], 3
.aws_loop:
        mov eax, [.aws_lba]
        mov ecx, [.aws_cnt]
        mov esi, [.aws_src]
        call ata_write_sectors_raw
        jnc .aws_ok
%ifdef ATV1_CONTROLLED_INIT
        jmp .aws_oob
%endif
        mov edi, [.aws_dev]
        mov dx, [edi + ATA_DEV_CTL]
        mov al, 0x04
        out dx, al
        mov ecx, 5000
.aws_delay:
        loop .aws_delay
        xor al, al
        out dx, al
        mov ebx, [edi + ATA_DEV_PORT]
        call ata_wait_ready_dev
        dec dword [.aws_tries]
        jnz .aws_loop

        mov esi, msg_ata_write_err
        call vga_print
        popad
        stc
        ret
.aws_ok:
        popad
        ; A successful write may have changed blocks the caches still hold.
        call blk_cache_flush
        call pc_invalidate
        clc
        ret
.aws_oob:
        popad
        stc
        ret
.aws_injected:
        stc
        ret
.aws_dev:   dd 0
.aws_lba:   dd 0
.aws_cnt:   dd 0
.aws_src:   dd 0
.aws_tries: dd 0

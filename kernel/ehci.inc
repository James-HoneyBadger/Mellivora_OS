;=======================================================================
; ehci.inc - USB 2.0 EHCI host controller: HID keyboard on the periodic
; schedule and control transfers on the asynchronous schedule.
;
; The UHCI driver (kernel/usb.inc) covers the chipsets the era's machines
; actually shipped with. UTM, and QEMU's usb-ehci device, present a USB 2.0
; controller instead, and a machine whose only keyboard is a USB keyboard on
; that controller would otherwise have none. This adds the EHCI half so the
; live installer's keyboard works where UHCI does not exist.
;
; Scope is deliberately the boot keyboard: control transfers (enumeration,
; SET_PROTOCOL, SET_IDLE) and one interrupt IN endpoint. Bulk/iso transfers
; and hub support are not here, so a USB stick still needs UHCI.
;
; QEMU's EHCI (and therefore UTM's) emulates the transaction translator, so a
; full-speed boot keyboard directly on a root port works without the split
; transaction dance real silicon needs. The QH endpoint speed is set from the
; port's line status, which is what the device actually is.
;
; Structure memory (all 4 KB-aligned pages from the frame allocator):
;   ehci_flbase  frame list: 1024 entries, each the periodic QH
;   ehci_mem     0x000 async QH (control EP0)        0x040 SETUP qTD
;                0x060 DATA qTD                       0x080 STATUS qTD
;                0x0A0 periodic QH (interrupt IN)     0x0E0 interrupt qTD
;   ehci_data    one page: control data and HID reports land at offset 0,
;                then are copied to/from the shared buffers in usb_mem.
;=======================================================================

PCI_PROGIF_EHCI   equ 0x20

; Capability registers (from the MMIO base).
EHCI_CAPLENGTH    equ 0x00
EHCI_HCSPARAMS    equ 0x04

; Operational registers (from MMIO base + CAPLENGTH).
EHCI_USBCMD       equ 0x00
EHCI_USBSTS       equ 0x04
EHCI_USBINTR      equ 0x08
EHCI_FRINDEX      equ 0x0C
EHCI_PERIODIC     equ 0x14
EHCI_ASYNC        equ 0x18
EHCI_CONFIGFLAG   equ 0x40
EHCI_PORTSC1      equ 0x44

EHCI_CMD_RUN      equ (1 << 0)
EHCI_CMD_HCRESET  equ (1 << 1)
EHCI_CMD_ASE      equ (1 << 4)
EHCI_CMD_PSE      equ (1 << 5)
EHCI_STS_HCHALT   equ (1 << 12)

EHCI_PORT_CCS     equ (1 << 0)
EHCI_PORT_PE      equ (1 << 2)
EHCI_PORT_PR      equ (1 << 8)
EHCI_PORT_LS      equ (3 << 10)      ; line status mask

; Queue head layout (48 bytes), offsets in dwords.
EHCI_QH_LINK      equ 0
EHCI_QH_EPCHAR    equ 4
EHCI_QH_EPCAP     equ 8
EHCI_QH_CUR       equ 12
EHCI_QH_NEXT      equ 16
EHCI_QH_ALTNEXT   equ 20
EHCI_QH_TOKEN     equ 24
EHCI_QH_BUF0      equ 28

; qTD layout (32 bytes), offsets in dwords.
EHCI_QTD_NEXT     equ 0
EHCI_QTD_ALT      equ 4
EHCI_QTD_TOKEN    equ 8
EHCI_QTD_BUF0     equ 12

; qTD token fields.
EHCI_T_ACTIVE     equ (1 << 7)
EHCI_T_HALT       equ (1 << 6)
EHCI_T_DBERR      equ (1 << 5)
EHCI_T_BABBLE     equ (1 << 4)
EHCI_T_XACTERR    equ (1 << 3)
EHCI_T_MISSED     equ (1 << 2)
EHCI_T_DTOGGLE    equ (1 << 31)
EHCI_T_IOC        equ (1 << 15)
EHCI_T_ERRMASK    equ (EHCI_T_HALT | EHCI_T_DBERR | EHCI_T_BABBLE | EHCI_T_XACTERR | EHCI_T_MISSED)
EHCI_PID_OUT      equ 0x00
EHCI_PID_IN       equ 0x01
EHCI_PID_SETUP    equ 0x02

; Endpoint characteristics fields.
EHCI_EPS_FULL     equ 0
EHCI_EPS_LOW      equ 1
EHCI_EPS_HIGH     equ 2
EHCI_EC_DTC       equ (1 << 14)
EHCI_EC_H         equ (1 << 15)     ; head of the async reclamation list
EHCI_EC_C         equ (1 << 27)

; Link pointer bits.
EHCI_PTR_T        equ 1              ; terminate
EHCI_PTR_QH       equ 2              ; points at a queue head

; Structure offsets inside ehci_mem.
EHCI_AQH          equ 0x000
EHCI_SETUP_QTD    equ 0x040
EHCI_DATA_QTD     equ 0x060
EHCI_STATUS_QTD   equ 0x080
EHCI_PQH          equ 0x0A0
EHCI_INTR_QTD     equ 0x0E0

;-----------------------------------------------------------------------
; ehci_mmio_read / ehci_mmio_write - dword MMIO access at [ehci_opbase]+offset
;   In : EAX = register offset, EAX = value (write)
;   Out: EAX = value (read)
;-----------------------------------------------------------------------
ehci_mmio_read:
        add eax, [ehci_opbase]
        mov eax, [eax]
        ret

ehci_mmio_write:
        push ebx
        mov ebx, eax
        add ebx, [ehci_opbase]
        mov [ebx], ecx
        pop ebx
        ret

;-----------------------------------------------------------------------
; ehci_init - bind an EHCI controller, if the machine has one and no UHCI
;   Out: CF=0 and [usb_hc]=1 when bound, CF=0 and [usb_hc]=0 when none
;-----------------------------------------------------------------------
ehci_init:
        pushad
        mov dword [usb_hc], 0
        mov dword [usb_mmio], 0
        mov dword [ehci_opbase], 0
        mov dword [ehci_flbase], 0
        mov dword [ehci_mem], 0

        xor edx, edx
.next_dev:
        cmp edx, [pci_dev_count]
        jge .no_controller
        mov esi, edx
        imul esi, PCI_ENTRY_SIZE
        add esi, pci_dev_table
        movzx eax, byte [esi + 4]       ; bus
        shl eax, 16
        movzx ecx, byte [esi + 5]       ; dev
        shl ecx, 8
        or eax, ecx
        movzx ecx, byte [esi + 6]       ; fn
        or eax, ecx
        mov [.bdf], eax

        mov ebx, PCI_OFF_CLASS
        call pci_read_config32
        mov ecx, eax
        shr ecx, 24
        cmp cl, PCI_CLASS_SERIAL
        jne .next
        mov ecx, eax
        shr ecx, 16
        and ecx, 0xFF
        cmp cl, PCI_SUBCLASS_USB
        jne .next
        mov ecx, eax
        shr ecx, 8
        and ecx, 0xFF
        cmp cl, PCI_PROGIF_EHCI
        jne .next

        ; BAR0 (config 0x10): memory space.
        mov eax, [.bdf]
        mov ebx, 0x10
        call pci_read_config32
        test al, 1
        jnz .next                      ; an I/O BAR is not an EHCI one
        and eax, 0xFFFFFFF0
        test eax, eax
        jz .next
        mov [usb_mmio], eax

        ; Bus-master and memory-space enable.
        mov eax, [.bdf]
        mov ebx, 0x04
        call pci_read_config32
        or eax, (1 << 2) | (1 << 1)
        mov ecx, eax
        mov eax, [.bdf]
        mov ebx, 0x04
        call pci_write_config32

        call ehci_start
        jc .failed
        mov dword [usb_hc], 1
        mov eax, [ehci_ports]
        mov [usb_ports], eax           ; the boot path scans every port
        call ehci_probe_ports
        popad
        clc
        ret

.failed:
        mov dword [usb_mmio], 0
        mov dword [ehci_opbase], 0
        jmp .next
.next:
        inc edx
        jmp .next_dev
.no_controller:
        popad
        clc
        ret
.bdf:   dd 0

;-----------------------------------------------------------------------
; ehci_start - map the MMIO page, reset, build schedules, and run
;   Out: CF=0 when running, CF=1 otherwise
;-----------------------------------------------------------------------
ehci_start:
        pushad
        ; Map the MMIO page 1:1 (virtual == physical) so the registers can be
        ; addressed directly. The BAR sits in the MMIO hole, above the RAM the
        ; boot paging maps.
        mov eax, [usb_mmio]
        and eax, ~0xFFF
        mov ebx, eax
        mov ecx, PG_PRESENT | PG_WRITABLE
        call paging_map_page_all

        ; CAPLENGTH names the operational register block.
        mov eax, [usb_mmio]
        movzx ecx, byte [eax + EHCI_CAPLENGTH]
        add eax, ecx
        mov [ehci_opbase], eax

        ; Port count (HCSPARAMS bits 3:0); the boot scan reads each.
        mov eax, [usb_mmio]
        mov eax, [eax + EHCI_HCSPARAMS]
        and eax, 0xF
        mov [ehci_ports], eax

        ; Reset, then route ports to the EHCI (configure flag).
        mov eax, EHCI_USBCMD
        mov ecx, EHCI_CMD_HCRESET
        call ehci_mmio_write
        mov ebp, 100000
.wait_reset:
        mov eax, EHCI_USBCMD
        call ehci_mmio_read
        test eax, EHCI_CMD_HCRESET
        jz .reset_done
        dec ebp
        jnz .wait_reset
        jmp .fail
.reset_done:
        mov eax, EHCI_CONFIGFLAG
        mov ecx, 1
        call ehci_mmio_write

        ; Structure pages: frame list, QHs/qTDs, and the shared data page.
        call pmm_alloc_page
        test eax, eax
        jz .fail
        mov [ehci_flbase], eax
        call pmm_alloc_page
        test eax, eax
        jz .fail
        mov [ehci_mem], eax
        call pmm_alloc_page
        test eax, eax
        jz .fail
        mov [ehci_data], eax

        ; Zero all three pages (the allocator does not promise clear memory).
        mov edi, [ehci_flbase]
        xor eax, eax
        mov ecx, 1024
        cld
        rep stosd
        mov edi, [ehci_mem]
        mov ecx, 1024
        rep stosd
        mov edi, [ehci_data]
        mov ecx, 1024
        rep stosd

        ; --- async queue head (control endpoint) -----------------------
        ; Circular list of one: its horizontal link points at itself.
        mov ebx, [ehci_mem]
        add ebx, EHCI_AQH
        mov eax, ebx
        or eax, EHCI_PTR_QH
        mov [ebx + EHCI_QH_LINK], eax
        mov eax, 8                     ; max packet 8 until the descriptor says
        shl eax, 16
        or eax, EHCI_EC_DTC | EHCI_EC_C | EHCI_EC_H
        or eax, (EHCI_EPS_FULL << 12)
        or eax, (0 << 8)               ; endpoint 0
        mov [ebx + EHCI_QH_EPCHAR], eax
        mov dword [ebx + EHCI_QH_EPCAP], 0
        mov dword [ebx + EHCI_QH_CUR], 0
        mov dword [ebx + EHCI_QH_NEXT], EHCI_PTR_T
        mov dword [ebx + EHCI_QH_TOKEN], 0

        ; --- periodic queue head (interrupt IN) ------------------------
        mov ebx, [ehci_mem]
        add ebx, EHCI_PQH
        mov dword [ebx + EHCI_QH_LINK], EHCI_PTR_T
        mov eax, 8                     ; HID report max packet
        shl eax, 16
        or eax, (EHCI_EPS_FULL << 12)
        or eax, (1 << 8)               ; endpoint 1 (filled later)
        mov [ebx + EHCI_QH_EPCHAR], eax
        mov dword [ebx + EHCI_QH_EPCAP], 0
        mov dword [ebx + EHCI_QH_CUR], 0
        mov dword [ebx + EHCI_QH_NEXT], EHCI_PTR_T
        mov dword [ebx + EHCI_QH_TOKEN], 0

        ; Every frame points at the periodic queue head.
        mov eax, [ehci_mem]
        add eax, EHCI_PQH
        or eax, EHCI_PTR_QH
        mov edi, [ehci_flbase]
        mov ecx, 1024
        rep stosd

        ; Schedule base registers.
        mov eax, EHCI_ASYNC
        mov ecx, [ehci_mem]
        add ecx, EHCI_AQH
        call ehci_mmio_write
        mov eax, EHCI_PERIODIC
        mov ecx, [ehci_flbase]
        call ehci_mmio_write

        ; Clear status, then run all three parts.
        mov eax, EHCI_USBSTS
        mov ecx, 0x3F
        call ehci_mmio_write
        mov eax, EHCI_USBCMD
        mov ecx, EHCI_CMD_RUN | EHCI_CMD_ASE | EHCI_CMD_PSE
        call ehci_mmio_write

        ; A controller that cannot walk the schedule halts.
        mov ebp, 200000
.wait_run:
        mov eax, EHCI_USBSTS
        call ehci_mmio_read
        test eax, EHCI_STS_HCHALT
        jz .running
        dec ebp
        jnz .wait_run
        jmp .fail
.running:
        mov dword [usb_running], 1
        popad
        clc
        ret
.fail:
        mov dword [usb_running], 0
        popad
        stc
        ret

;-----------------------------------------------------------------------
; ehci_probe_ports - count connected ports and enumerate the first device
;
; Mirrors the tail of usb_init for UHCI: report the controller, then a
; device or an empty bus, and hand the device to the shared enumeration.
;-----------------------------------------------------------------------
ehci_probe_ports:
        pushad
        LOGBOOT LOG_INFO, msg_usb_ehci

        mov dword [usb_connected], 0
        xor ebx, ebx
.scan:
        cmp ebx, [ehci_ports]
        jae .done_scan
        mov al, bl
        call usb_port_status
        test eax, EHCI_PORT_CCS
        jz .next
        inc dword [usb_connected]
.next:
        inc ebx
        jmp .scan
.done_scan:
        cmp dword [usb_connected], 0
        je .empty
        LOGBOOT LOG_INFO, msg_usb_connected
        call usb_enumerate
        jmp .out
.empty:
        LOGBOOT LOG_INFO, msg_usb_empty
.out:
        popad
        ret

;-----------------------------------------------------------------------
; ehci_control - one control transfer (setup, data, status) on the async QH
;   Same ABI as usb_control: reads [usb_xfer_*], sets CF, EAX = bytes moved.
;-----------------------------------------------------------------------
ehci_control:
        pushad
        cmp dword [usb_running], 0
        je .fail

        mov ebx, [ehci_mem]
        add ebx, EHCI_AQH

        ; Update the endpoint characteristics: device address and, when the
        ; descriptor probe has measured it, the real max packet.
        mov esi, [usb_xfer_addr]
        mov eax, [ebx + EHCI_QH_EPCHAR]
        and eax, ~0x7F
        or eax, esi
        mov ecx, [usb_dev_maxpkt]
        test ecx, ecx
        jz .mpkt_done
        cmp ecx, 8
        jbe .mpkt_done                 ; 8 is already what the QH carries
        and eax, ~(0x7FF << 16)
        shl ecx, 16
        or eax, ecx
.mpkt_done:
        mov [ebx + EHCI_QH_EPCHAR], eax

        mov edi, [ehci_mem]
        add edi, EHCI_SETUP_QTD
        mov esi, [ehci_mem]
        add esi, EHCI_DATA_QTD
        mov ebp, [ehci_mem]
        add ebp, EHCI_STATUS_QTD

        mov edx, [usb_xfer_len]
        mov eax, edx
        and eax, 0x7FFF
        shl eax, 16                    ; total bytes in bits 30:16 (actual, 0 = none)

        ; --- SETUP qTD ---
        mov dword [edi + EHCI_QTD_ALT], EHCI_PTR_T
        mov ecx, (8 << 16) | (EHCI_PID_SETUP << 8) | EHCI_T_ACTIVE | EHCI_T_IOC
        mov [edi + EHCI_QTD_TOKEN], ecx
        mov ecx, [ehci_data]
        mov [edi + EHCI_QTD_BUF0], ecx
        mov ecx, [usb_xfer_setup]
        mov [.setup_src], ecx
        ; Copy the 8-byte setup packet to the page-aligned data buffer.
        push esi
        push edi
        mov esi, [.setup_src]
        mov edi, [ehci_data]
        mov ecx, 2
        cld
        rep movsd
        pop edi
        pop esi

        ; --- DATA qTD (when there is one) ---
        test edx, edx
        jz .no_data
        mov dword [esi + EHCI_QTD_ALT], EHCI_PTR_T
        mov ecx, eax
        or ecx, EHCI_T_DTOGGLE | EHCI_T_ACTIVE | EHCI_T_IOC
        or ecx, (EHCI_PID_IN << 8)
        mov [esi + EHCI_QTD_TOKEN], ecx
        mov ecx, [ehci_data]
        mov [esi + EHCI_QTD_BUF0], ecx
        mov ecx, esi
        mov [edi + EHCI_QTD_NEXT], ecx
        jmp .status
.no_data:
        mov ecx, ebp
        mov [edi + EHCI_QTD_NEXT], ecx

        ; --- STATUS qTD ---
.status:
        mov dword [ebp + EHCI_QTD_ALT], EHCI_PTR_T
        test edx, edx
        jz .status_in
        mov ecx, EHCI_T_DTOGGLE | EHCI_T_ACTIVE | EHCI_T_IOC
        or ecx, (EHCI_PID_OUT << 8)
        jmp .status_token
.status_in:
        mov ecx, EHCI_T_DTOGGLE | EHCI_T_ACTIVE | EHCI_T_IOC
        or ecx, (EHCI_PID_IN << 8)
.status_token:
        mov [ebp + EHCI_QTD_TOKEN], ecx
        mov dword [ebp + EHCI_QTD_BUF0], 0
        mov dword [ebp + EHCI_QTD_NEXT], EHCI_PTR_T
        test edx, edx
        jz .chain_ok
        mov ecx, ebp
        mov [esi + EHCI_QTD_NEXT], ecx
.chain_ok:

        ; Activate the chain. The overlay's next pointer starts the walk, the
        ; current pointer names the qTD the controller fetches next, and the
        ; overlay token carries the first qTD's token (ACTIVE set) - that is
        ; the handshake QEMU's EHCI model expects before it will fetch a qTD.
        mov ecx, edi
        mov [ebx + EHCI_QH_NEXT], ecx
        mov [ebx + EHCI_QH_CUR], ecx
        mov eax, [edi + EHCI_QTD_TOKEN]
        mov [ebx + EHCI_QH_TOKEN], eax

        ; QEMU's EHCI is event driven: the overlay token drops ACTIVE as soon
        ; as the last packet completes, but the controller still has to write
        ; the final qTD back. Reusing the qTDs before that writeback lands
        ; races the controller and silently kills the next transfer, so wait
        ; for the last qTD's writeback (its in-memory ACTIVE bit) as well.
        mov [.status_ptr], ebp
        mov ebp, 2000000
.poll:
        mov eax, [ebx + EHCI_QH_TOKEN]
        test eax, EHCI_T_ACTIVE
        jz .done
        dec ebp
        jnz .poll
        jmp .fail

.done:
        mov ebp, [.status_ptr]
        mov ecx, 2000000
.wb_wait:
        mov eax, [ebp + EHCI_QTD_TOKEN]
        test eax, EHCI_T_ACTIVE
        jz .wb_done
        dec ecx
        jnz .wb_wait
        jmp .fail
.wb_done:
        mov eax, [ebx + EHCI_QH_TOKEN]
        test eax, EHCI_T_ERRMASK
        jnz .fail_after
        ; Copy the data stage back to the shared descriptor buffer.
        mov edx, [usb_xfer_len]
        test edx, edx
        jz .no_copy
        mov esi, [ehci_data]
        mov edi, [usb_xfer_buf]
        mov ecx, edx
        add ecx, 3
        shr ecx, 2
        cld
        rep movsd
.no_copy:
        mov eax, [usb_xfer_len]
        mov [.result], eax
        popad
        mov eax, [.result]
        clc
        ret
.fail_after:
        mov ebx, [ehci_mem]
        add ebx, EHCI_AQH
        mov eax, [ebx + EHCI_QH_TOKEN]
        mov [usb_td_status + 0], eax
        mov dword [usb_td_status + 4], 0
        mov dword [usb_td_status + 8], 0
.fail:
        mov esi, msg_ehci_xfer_fail
        call serial_print
        mov ebx, [ehci_mem]
        add ebx, EHCI_AQH
        mov eax, ebx
        call serial_print_hex
        mov eax, [ebx + EHCI_QH_TOKEN]
        call serial_print_hex
        mov edi, [ehci_mem]
        add edi, EHCI_SETUP_QTD
        mov eax, [edi + EHCI_QTD_TOKEN]
        call serial_print_hex
        mov al, 0x0A
        call serial_putchar
        popad
        stc
        ret
.setup_src: dd 0
.result:    dd 0
.status_ptr: dd 0

;-----------------------------------------------------------------------
; ehci_port_reset - reset one root port and wait for it to be enabled
;   AL = port index (0-based); CF=0 when enabled
;-----------------------------------------------------------------------
ehci_port_reset:
        pushad
        movzx eax, al
        shl eax, 2                     ; PORTSCn are 4 bytes apart
        add eax, EHCI_PORTSC1
        mov [.off], eax

        ; Power the port, then reset. QEMU's ports are always powered; the
        ; write is harmless where the controller already powers them.
        mov eax, [.off]
        call ehci_mmio_read
        mov ecx, eax
        mov eax, [.off]
        or ecx, EHCI_PORT_PR
        call ehci_mmio_write
        mov ecx, 50
        call smp_delay_ms

        ; Clear reset, then wait for the port to report itself enabled.
        mov eax, [.off]
        call ehci_mmio_read
        mov ecx, eax
        and ecx, ~EHCI_PORT_PR
        mov eax, [.off]
        call ehci_mmio_write
        mov ecx, 50
        call smp_delay_ms

        mov eax, [.off]
        call ehci_mmio_read
        test eax, EHCI_PORT_PE
        jz .no
        ; Remember the line status -> QH endpoint speed.
        mov ecx, eax
        and ecx, EHCI_PORT_LS
        shr ecx, 10
        mov [ehci_port_speed], ecx
        clc
        jmp .out
.no:
        stc
.out:
        popad
        ret
.off:   dd 0

;-----------------------------------------------------------------------
; ehci_intr_in - one interrupt IN transfer, waited out (the boot-time proof)
;   Out: CF=0 and EAX = bytes read
;-----------------------------------------------------------------------
ehci_intr_in:
        pushad
        call ehci_hid_arm
        jc .fail
        mov ebx, [ehci_mem]
        add ebx, EHCI_PQH
        mov ebp, 20
.poll:
        mov eax, [ebx + EHCI_QH_TOKEN]
        test eax, EHCI_T_ACTIVE
        jz .done
        mov ecx, 1
        call smp_delay_ms
        dec ebp
        jnz .poll
        jmp .fail
.done:
        mov eax, [ebx + EHCI_QH_TOKEN]
        test eax, EHCI_T_ERRMASK
        jnz .fail
        mov eax, 8
        mov [.result], eax
        popad
        mov eax, [.result]
        clc
        ret
.fail:
        popad
        stc
        ret
.result: dd 0

;-----------------------------------------------------------------------
; ehci_hid_arm - hang a fresh interrupt qTD on the periodic QH
;   Out: CF=0 when armed
;-----------------------------------------------------------------------
ehci_hid_arm:
        pushad
        cmp dword [usb_hid_ep], 0
        je .fail
        mov ebx, [ehci_mem]
        add ebx, EHCI_PQH

        ; Endpoint characteristics: address, endpoint, speed, max packet.
        mov eax, [usb_dev_addr]
        mov ecx, [usb_hid_ep]
        and ecx, 0x0F
        shl ecx, 8
        or eax, ecx
        mov ecx, [usb_hid_maxpkt]
        test ecx, ecx
        jz .max_ok
        cmp ecx, 8
        jbe .max_ok
        and eax, ~(0x7FF << 16)
        shl ecx, 16
        or eax, ecx
.max_ok:
        mov ecx, [ehci_port_speed]
        test ecx, ecx
        jz .speed_ok
        cmp ecx, 1
        je .speed_low
        mov ecx, EHCI_EPS_LOW
        jmp .speed_set
.speed_low:
        mov ecx, EHCI_EPS_FULL
        jmp .speed_set
.speed_ok:
        mov ecx, EHCI_EPS_FULL
.speed_set:
        shl ecx, 12
        or eax, ecx
        mov [ebx + EHCI_QH_EPCHAR], eax

        ; The qTD: 8-byte IN into the shared data page.
        mov edi, [ehci_mem]
        add edi, EHCI_INTR_QTD
        mov dword [edi + EHCI_QTD_ALT], EHCI_PTR_T
        mov dword [edi + EHCI_QTD_TOKEN], (8 << 16) | (EHCI_PID_IN << 8) | EHCI_T_ACTIVE | EHCI_T_IOC
        mov eax, [ehci_data]
        mov [edi + EHCI_QTD_BUF0], eax
        mov dword [edi + EHCI_QTD_NEXT], EHCI_PTR_T

        ; Arm: overlay next and current = qTD, overlay token = the qTD's token
        ; with ACTIVE set - the handshake QEMU's EHCI model expects.
        mov [ebx + EHCI_QH_NEXT], edi
        mov [ebx + EHCI_QH_CUR], edi
        mov eax, [edi + EHCI_QTD_TOKEN]
        mov [ebx + EHCI_QH_TOKEN], eax
        mov dword [usb_hid_armed], 1
        popad
        clc
        ret
.fail:
        popad
        stc
        ret

;-----------------------------------------------------------------------
; ehci_hid_poll - poll the interrupt qTD, no waiting; feed reports upward
;
; Mirrors usb_hid_poll: when a report completed, copy it to the shared HID
; buffer and hand it to usb_hid_process_report, then re-arm.
;-----------------------------------------------------------------------
ehci_hid_poll:
        pushad
        cmp dword [usb_hid_ep], 0
        je .out
        mov ebx, [ehci_mem]
        add ebx, EHCI_PQH
        mov eax, [ebx + EHCI_QH_TOKEN]
        test eax, EHCI_T_ACTIVE
        jnz .out                        ; controller is still working the qTD
        test eax, EHCI_T_ERRMASK
        jnz .rearm                      ; errored: drop and retry
        ; A report landed: copy it to the shared buffer and translate.
        mov esi, [ehci_data]
        mov edi, [usb_mem]
        add edi, USB_HID_BUF
        mov ecx, 2
        cld
        rep movsd
        call usb_hid_process_report
.rearm:
        call ehci_hid_arm
.out:
        popad
        ret

;-----------------------------------------------------------------------
; data
;-----------------------------------------------------------------------
ehci_ports:      dd 0
ehci_port_speed: dd 0
ehci_data:       dd 0
msg_ehci_xfer_fail: db "EHCI_XFER_FAIL qh token setuptok: ", 0

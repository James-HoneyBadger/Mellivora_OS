%ifdef ATV1_RESIDENT_G3
; Retain the validated HB_Boot polling path: no new controller reset or DMA.
atv1_usb_find:
        mov eax, 1
        ret
atv1_usb_poll:
        call dword [BOOTINFO_BASE + 0x90]
        ret
%else
; SPDX-License-Identifier: GPL-3.0-only
; The bounded, input-only UHCI transport is built from the qualified HB_Boot
; driver. It occupies a reserved, disjoint range below PROGRAM_BASE.
ATV_USB_BASE equ 0x004d0000
atv1_usb_find:
        cmp dword [BOOTINFO_KERNEL_SIZE], ATV_USB_BASE - 0x00100000
        ja .reject
        mov esi, atv1_usb_blob
        mov edi, ATV_USB_BASE
        mov ecx, atv1_usb_blob_end - atv1_usb_blob
        rep movsb
        mov eax, ATV_USB_BASE
        call eax
        ret
.reject:
        xor eax, eax
        ret
atv1_usb_poll:
        cmp dword [BOOTINFO_KERNEL_SIZE], ATV_USB_BASE - 0x00100000
        ja .unavailable
        mov eax, ATV_USB_BASE + 5
        call eax
        ret
.unavailable:
        xor eax, eax
        ret
atv1_usb_blob:
%ifdef ATV1_QEMU_INPUT
        incbin "Experiment/AppleTV1/boot/controlled/usb/build/usb-qemu.bin"
%else
        incbin "Experiment/AppleTV1/boot/controlled/usb/build/usb.bin"
%endif
atv1_usb_blob_end:

%endif

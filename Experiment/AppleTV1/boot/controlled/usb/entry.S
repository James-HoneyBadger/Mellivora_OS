/* SPDX-License-Identifier: GPL-3.0-only */
.section .text.entry,"ax",@progbits
.code32
.global _start
_start:
    jmp usb_start_wrapper
    jmp usb_poll_wrapper
.section .note.GNU-stack,"",@progbits

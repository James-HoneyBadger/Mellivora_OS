/* SPDX-License-Identifier: GPL-3.0-only */
.section .text.entry,"ax",@progbits
.code32
.global _start
.type _start,@function
_start:
    cli
    cld
    /* The known Apple TV handoff supplies the boot argument block in EAX.
       Use our own stack, never the firmware stack. */
    movl $atv_stack_top, %esp
    andl $-16, %esp
    xorl %ebp, %ebp
    subl $12, %esp
    pushl %eax
    call probe_main
1:
    cli
    hlt
    jmp 1b
.size _start, .-_start

/* File-backed zeroes, not an implicit BSS allocation. */
.section .data.stack,"aw",@progbits
.balign 16
.space 16384, 0
atv_stack_top:
.section .note.GNU-stack,"",@progbits

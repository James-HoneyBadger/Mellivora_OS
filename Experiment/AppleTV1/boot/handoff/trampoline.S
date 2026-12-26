/* SPDX-License-Identifier: GPL-3.0-only */
.section .text,"ax",@progbits
.code32
.global atv_enter_relocated
.type atv_enter_relocated,@function
atv_enter_relocated:
    movl 4(%esp), %eax
    movl 8(%esp), %esi
    jmp *%eax
.size atv_enter_relocated, .-atv_enter_relocated

/* Everything between these symbols is copied byte-for-byte into fresh RAM.
 * No absolute references to old loader code/data. ESI = transfer record.
 * The old image at 1 MiB may be destroyed after entering this stub.
 */
.global atv_thunk_start, atv_thunk_end, atv_thunk_gdt
.type atv_thunk_start,@function
atv_thunk_start:
    cli
    cld
    movl %esi, %ebp
    movl 24(%ebp), %esp
    movl 0(%ebp), %esi
    movl 4(%ebp), %ecx
    movl $0x00100000, %edi
    rep movsb
    movl 8(%ebp), %esi
    movl 12(%ebp), %ecx
    movl $0x00800000, %edi
    rep movsb
    movl 16(%ebp), %esi
    movl 20(%ebp), %ecx
    movl $0x007F0000, %edi
    rep movsb

    lgdt 28(%ebp)
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movl $0x007F0000, %esp
    xorl %ebp, %ebp
    movl $0x31565441, %eax
    movl $0x007F0000, %esi
    ljmp $0x08, $0x00100000
.balign 8
atv_thunk_gdt:
    .quad 0
    .quad 0x00CF9A000000FFFF
    .quad 0x00CF92000000FFFF
atv_thunk_end:
.size atv_thunk_start, .-atv_thunk_start
.section .note.GNU-stack,"",@progbits

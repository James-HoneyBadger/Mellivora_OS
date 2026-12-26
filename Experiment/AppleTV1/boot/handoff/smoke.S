/* SPDX-License-Identifier: GPL-3.0-only */
/* Synthetic firmware for a diskless QEMU-only handoff test.
 * Not Apple firmware and not an Apple TV hardware emulator.
 */
.section .multiboot,"a",@progbits
.balign 4
.long 0x1BADB002, 0, -(0x1BADB002)

.section .text,"ax",@progbits
.code32
.global smoke_start
smoke_start:
    cli
    cld
    lgdt smoke_gdtr
    ljmp $0x08, $smoke_flat
smoke_flat:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movl $smoke_stack_top, %esp

    /* Our test image lives at 192 MiB, outside all live/scratch writes.
     * The Mach-O packer maps file offsets linearly from its 1 MiB base.
     */
    movl $smoke_macho, %esi
    movl $0x00100000, %edi
    movl $(smoke_macho_end - smoke_macho), %ecx
    rep movsb
    movl $smoke_args, %esi
    movl $0x0F001000, %edi
    movl $(smoke_args_end - smoke_args), %ecx
    rep movsb
    movl $smoke_map, %esi
    movl $0x0F002000, %edi
    movl $(smoke_map_end - smoke_map), %ecx
    rep movsb
    movl $0x0F001000, %eax
    movl $0x00101000, %edx
    jmp *%edx

.balign 8
smoke_gdt:
    .quad 0
    .quad 0x00CF9A000000FFFF
    .quad 0x00CF92000000FFFF
smoke_gdtr:
    .word 23
    .long smoke_gdt

.section .data,"aw",@progbits
.balign 16
smoke_stack:
.space 4096, 0
smoke_stack_top:
smoke_args:
.incbin "args.bin"
smoke_args_end:
smoke_map:
.incbin "map.bin"
smoke_map_end:
smoke_macho:
.incbin "macho.bin"
smoke_macho_end:
.section .note.GNU-stack,"",@progbits

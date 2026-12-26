/* SPDX-License-Identifier: GPL-3.0-only */
OUTPUT_FORMAT(elf32-i386)
OUTPUT_ARCH(i386)
ENTRY(_start)
PHDRS {
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}
SECTIONS {
    /* Leave a 4 KiB page for the Mach-O header at 1 MiB. */
    . = 0x00101000;
    .text : { KEEP(*(.text.entry)) *(.text .text.*) } :text
    .rodata : { *(.rodata .rodata.*) } :text
    . = ALIGN(0x1000);
    .data : { *(.data .data.*) } :data
    .bss : { *(.bss .bss.*) *(COMMON) } :data
    atv_image_end = ALIGN(0x1000);
    ASSERT(SIZEOF(.bss) == 0, "probe cannot have implicit BSS")
    /DISCARD/ : { *(.eh_frame*) *(.note*) *(.comment*) }
}

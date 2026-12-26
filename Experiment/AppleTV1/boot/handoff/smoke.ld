/* SPDX-License-Identifier: GPL-3.0-only */
OUTPUT_FORMAT(elf32-i386)
OUTPUT_ARCH(i386)
ENTRY(smoke_start)
PHDRS {
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}
SECTIONS {
    . = 0x0C000000;
    .multiboot : { KEEP(*(.multiboot)) } :text
    .text : { *(.text*) } :text
    . = ALIGN(0x1000);
    .data : { *(.data*) } :data
    /DISCARD/ : { *(.note*) *(.comment*) }
}

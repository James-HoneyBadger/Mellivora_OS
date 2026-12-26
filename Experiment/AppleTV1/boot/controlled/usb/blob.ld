/* SPDX-License-Identifier: GPL-3.0-only */
OUTPUT_FORMAT(elf32-i386)
OUTPUT_ARCH(i386)
ENTRY(_start)
SECTIONS {
  . = 0x004d0000;
  .text : { KEEP(*(.text.entry)) *(.text .text.*) *(.rodata .rodata.*) }
  . = ALIGN(4096);
  .data : { *(.data .data.*) }
  .bss : { *(.bss .bss.*) *(COMMON) }
  atv_image_end = .;
  ASSERT(SIZEOF(.bss)==0, "USB blob has implicit BSS")
  ASSERT(atv_image_end<=0x00500000, "USB blob exceeds reserved range")
  /DISCARD/ : { *(.eh_frame*) *(.note*) *(.comment*) }
}

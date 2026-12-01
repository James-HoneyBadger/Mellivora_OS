/*
 * prog.ld - where a C-built user program lands
 *
 * User programs are flat binaries loaded at PROGRAM_BASE (0x00500000) with the
 * user stack near the top of the same 1 MB window (kernel.asm). There is no
 * loader to relocate anything, so the link address is the load address and the
 * entry must be the first byte of the file: _start goes in .text.entry.
 *
 * .bss is folded into the PROGBITS .data output section. The window is reused
 * between programs, so a section that emitted no bytes would start life full
 * of whatever ran last; materialising the zeros is cheaper than a loader-side
 * clear and cannot be forgotten.
 */
OUTPUT_FORMAT(elf32-i386)
ENTRY(_start)

/*
 * One segment per permission, declared explicitly: GNU ld otherwise merges
 * .text, .rodata and .data into a single RWX LOAD segment, while lld splits
 * them - two hosts then disagree about what the image's program headers say.
 * The kernel loads each PT_LOAD segment from p_offset to p_vaddr regardless of
 * how many there are (kernel/util.inc), so the split is the reproducible form.
 */
PHDRS
{
    text   PT_LOAD FLAGS(5);   /* R E */
    rodata PT_LOAD FLAGS(4);   /* R   */
    data   PT_LOAD FLAGS(6);   /* RW  */
}

SECTIONS
{
    . = 0x00500000;

    .text : {
        *(.text.entry)
        *(.text .text.*)
    } :text

    .rodata : {
        *(.rodata .rodata.*)
    } :rodata

    .data : {
        *(.data.rel.ro .data.rel.ro.*)
        *(.data .data.*)
        *(.bss .bss.*)
        *(COMMON)
    } :data

    /DISCARD/ : {
        *(.comment)
        *(.note .note.*)
        *(.eh_frame .eh_frame_hdr)
    }
}

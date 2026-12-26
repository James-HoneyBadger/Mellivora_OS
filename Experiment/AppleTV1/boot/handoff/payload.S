/* SPDX-License-Identifier: GPL-3.0-only */
/* Inputs are produced by prepare_payload.py into this experiment's build dir. */
.section .data.payload,"aw",@progbits
.balign 16
.global atv_payload_kernel, atv_payload_kernel_end
atv_payload_kernel:
.incbin "build/kernel.payload"
atv_payload_kernel_end:
.balign 16
.global atv_payload_archive, atv_payload_archive_end
atv_payload_archive:
.incbin "build/archive.payload"
atv_payload_archive_end:
.balign 4
.global atv_payload_crc
atv_payload_crc:
.incbin "build/payload.crc"
.section .note.GNU-stack,"",@progbits

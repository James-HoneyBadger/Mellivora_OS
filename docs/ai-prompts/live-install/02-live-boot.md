# Phase 02 — live ISO without hard disk

Reuse El Torito stub and stage2 E820/GDT/kernel handoff where appropriate.
Design an optical boot payload containing kernel and individual-file
archive with manifest, not a complete destination disk image. Choose
BIOS CD reads into a bounded reserved RAM region or native ATAPI+ISO9660
after feasibility tests. Validate E820 and PMM reservation, kernel and
user address ranges, archive bounds, checksums, truncation and path
handling. Use a RAM block backend or suitable VFS root with real directory
semantics and writable ephemeral files. Reuse HBFS file operations and
VFS where sound; do not fall back to mounting or modifying a physical disk.
Expose explicit LIVE mode and clear data-loss warning. Boot with no HDD,
list and execute actual programs, create/edit/read files, test shell and
desktop, verify restart discards changes. Check attached sentinel disk is
unchanged. Produce live ISO candidate only after this gate.

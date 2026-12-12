# Phase 01 — hardware discovery and safe device selection

Reproduce UTM topology: primary IDE CD, secondary IDE hard disk, BIOS,
i8042=off, Cirrus VGA, default CPU separately. Identify actual failure using
serial and loader markers, not speculation. Fix bounded i8042 polling,
driver binding and CPU compatibility reporting. Audit every hard-coded ATA
port, drive select, DMA path and cache call. Implement explicit block-device
identity for primary/secondary, master/slave; enumerate ATA vs ATAPI;
validate LBA48 capabilities and capacity, logical sector size, range and
zero-count I/O; bounded timeout and error propagation. Do not silently pick
a different disk to write to. Disable DMA on nonqualified topology until
properly supported. Preserve boot-device identity through stage2, verify
mapping or refuse ambiguous selection. Audit caches, partition offsets and
locking before any multi-device writes. Test read-only enumeration first,
then synthetic disposable disks and sentinels on all four slots. Qualify
normal boot, secondary master boot and missing PS/2 behavior. No physical
disk, no real installer yet.

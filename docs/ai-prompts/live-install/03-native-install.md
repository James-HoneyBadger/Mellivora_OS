# Phase 03 — native file-by-file installation

From the live shell provide install command and optional menu UI. Explicit
disk identity, model/capacity and topology, typed target-specific destructive
confirmation, cancel and safe defaults. Refuse unsupported/ambiguous media
and current live source. Start with one supported legacy BIOS whole-disk MBR
layout, reserve stage2/kernel window, build partition metadata consistent with
actual fixed HBFS offsets. Do not claim arbitrary partitions or GPT boot.
Calculate target geometry with current 2 GiB bitmap ceiling, reject or
explicitly disclose unused capacity. Audit formatter: current normal format
uses v4, fixed HBFS_TOTAL_BLOCKS and incomplete error propagation; verify
mount/write support and implement a bounded installer-safe writable format
using existing compatible routines. Correct per-volume cache and state,
never swap live root globals unsafely. Create directories and install files
one by one with manifest, attributes and hashes; write stage1/stage2/kernel
as separate boot components. Mark bootable only after successful verification,
flush and verify, report partial failures and power-cut recovery. No copying
a prepared target filesystem image, no host-side population of target.
Test blank disks of multiple sizes, cancel, undersize, simulated write
failure, interrupted install, second disk sentinel, correct bootloader,
filesystem checker and installed app execution.

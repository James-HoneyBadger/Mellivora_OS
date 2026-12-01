# Mellivora Live & Install

Status: development candidate; no live ISO exists yet.

## Preserved proof of concept
Baseline 5684f75, feature/installer-qualification, contains the image
deployment ISO that passed 14 structure checks and three end-to-end checks,
plus manual QEMU installation reported by maintainer. UTM did not boot
after installation; observed CD on primary IDE and hard disk on secondary,
i8042 disabled. These are hypotheses to isolate, not confirmed root causes.
Keep old artifacts and test log in that worktree.

## Existing assets and design constraints
- install/boot/stage1.asm and installer.asm: El Torito boot and optical
  sector reads. Existing installer clones MELLIVORA.IMG; new one must not.
- stage2.asm: real-mode E820, chunked kernel load, protected-mode entry.
  A live archive needs bounded reserved RAM and distinct handoff.
- kernel/ata.inc and atadma.inc: primary-master PIO/DMA assumptions.
  Need explicit device selection; no automatic write fallback.
- kernel/hbfs.inc: fixed absolute LBAs and formatter uses fixed 2 GiB
  geometry. Writable filesystem version and error handling must be audited.
- kernel/volume.inc: partition inventory, not general multi-volume mounting.
- kernel/vfs.inc: HBFS, proc/dev/tmp routing; tmp is not a ready-made root.
- populate.py and tools/fsck_hbfs.py: host format oracle and offline validation,
  not the native installer. Use manifest and file-level archive, not disk image.
- Historical 02c18c1 and 6881919 document installer evolution; a8e45c5 is
  original Experimental ISO. 42fe95a records second-volume design lessons.

## Design
Boot ISO into actual OS, use ephemeral RAM-backed root, install individual
files and separate boot components onto explicitly selected supported disk.
Initial target BIOS/IDE only, current HBFS-compatible geometry. No UEFI,
USB boot, arbitrary partition editing, or full multi-volume support promised.
Separate test-only instrumentation from release behavior. User data is
never altered without a precise confirmed target.

## Gates
See docs/ai-prompts/live-install/00-KICKOFF.md through 04-restart-and-release.md.
Phase 01 initial change: bounded i8042 drain in kernel entry. Regression
test and multi-device work are pending. No claim of live boot or native
installation until observed.

## Browser edition

See docs/ai-prompts/live-install/05-browser-edition.md for the independent v86 feasibility result and browser release gate.

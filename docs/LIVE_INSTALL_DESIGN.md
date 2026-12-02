# Mellivora Live & Install

Status: development candidate. The live ISO boots the real kernel from CD with
no hard disk (Phase 02), the native file-by-file installer works from the live
shell (Phase 03), and the boot menu, restart, and empty-optical qualification
are done (Phase 04). Browser-edition work remains; nothing is published
without maintainer review.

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
- kernel/ata.inc: PIO driver now enumerates all four IDE slots
  (primary/secondary x master/slave), identifies ATA vs ATAPI, records
  capacity, logical sector size and LBA48 capability per device, and routes
  every read/write through one selected boot device; no automatic write
  fallback. kernel/atadma.inc remains primary-only and unwired.
- kernel/hbfs.inc: fixed absolute LBAs and formatter uses fixed 2 GiB
  geometry. Writable filesystem version and error handling must be audited.
- kernel/volume.inc: partition inventory, not general multi-volume mounting.
- kernel/vfs.inc: HBFS, proc/dev/tmp routing; tmp is not a ready-made root.
- populate.py and tools/fsck_hbfs.py: host format oracle and offline validation,
  not the native installer. Use manifest and file-level archive, not disk image.
- install/boot/liveboot.asm, kernel/live.inc, tools/build_live_archive.py,
  install/tools/build_live_iso.sh, tests/test_live.py: the Phase 02 live
  optical boot (file-level MVAR archive, RAM-backed root, end-to-end gate).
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
Phase 01: bounded i8042 drain in kernel entry (done), multi-device ATA
enumeration and boot-device selection (done, tests/test_multidev.py), and
multi-device qualification (done: sentinel untouched, secondary-master boot,
UTM CD-on-primary topology, ambiguous-selection refusal). The first-boot 8042
drain in the shell is bounded too (kernel/shell.inc): with the i8042 disabled
port 0x64 reads 0xFF forever, and an unbounded drain kept the shell from ever
reading input. An EHCI host-controller driver (kernel/ehci.inc) now brings up
a USB keyboard on machines whose only keyboard is a USB keyboard on USB 2.0,
the condition that originally wedged the installer wizard in UTM.
Phase 02: genuine live optical boot (done, tests/test_live.py). The disc is a
file-level archive, not a disk image: install/boot/liveboot.asm loads
/KERNEL.BIN and /LIVE.ARC from the ISO, reserves a RAM root, and enters
protected mode; the kernel formats the RAM root and populates it file by file
(kernel/live.inc, RAM backend in kernel/ata.inc). The live environment provides
the shell, file management, and the archive's user-mode programs with writable
temporary storage; attached disks are never written.
Phase 03: native file-by-file installation (done, tests/test_install.py). The
`install` shell command enumerates the real ATA disks (kept in their own slots
past the live RAM slot), requires explicit selection of Erase and Install on a separate confirmation screen (Go Back is the default), formats the disk with geometry derived from its capacity, creates
directories and installs every file from the archive, writes stage2 and the
kernel, verifies them, and only then writes the boot sector - an interrupted
install can never leave a disk that claims to boot. Cancel, undersize refusal,
simulated write failure, a second-disk sentinel, and booting the installed disk
are all proven.
Phase 04: restart and qualification (done, tests/test_install.py). The live
loader shows a boot menu - Try, Install, System Diagnostics, Boot from Hard
Disk - and waits for an explicit choice (it never times out); Install
auto-runs the installer and Diagnostics auto-runs sysinfo through a one-shot
boot-mode flag. The
completion screen asks for the media to be removed and Enter restarts through
the same reset path the shell's reboot uses (ACPI, 8042, CF9, triple-fault
fallbacks). The installed disk is proven to boot with an empty optical drive
still configured on the primary channel (the UTM topology) and to persist a
file across its own reboot. The manual UTM acceptance matrix (ordinary PC IDE,
CD-on-primary, disk-on-secondary, i8042 disabled) is recorded in
docs/live-install-utm-acceptance.md. Its keyboard condition is now automated
in QEMU: `-machine pc,i8042=off` with an EHCI USB keyboard reaches the shell,
types through the installer wizard, verifies the install and boots the
installed disk - the exact path that failed in UTM. The matrix still awaits a
human run on UTM itself; a reproducible release candidate and publication
require maintainer approval.

## Automatic disc lifecycle
`make live` still builds the disc by hand. `make live-publish`
(tools/live_iso.py) is the supported way to replace it: it builds a staged
candidate from the current tree, removes every ALLOW_SKIP switch, runs the live,
install, EHCI-keyboard and capacity gates against those exact bytes, and only
then swaps `mellivora-live.iso` into place atomically with a provenance
manifest, a SHA-256 file and a retained generation of the previous image. A
failed or skipped gate, a candidate that changed during testing, or a tree that
moved mid-build leaves the published disc untouched. See
docs/LIVE_ISO_LIFECYCLE.md for the guarantees, the watcher, the CI/release
wiring and the recovery steps.

## Browser edition

See docs/ai-prompts/live-install/05-browser-edition.md for the independent v86
feasibility result and browser release gate. The independent probe (v86
0.5.494, pinned SeaBIOS/VGA BIOS) reached the kernel's core device, PMM and
heap init, then the kernel refused v86's family 6 model 7 CPU. The audit is
recorded in browser/CPU-COMPAT.md: v86 reports fxsr=1 sse=1 sse2=1 (as does
QEMU's family-6 qemu32), so the sole blocker is the `family >= 15` proxy in
cpu_require_pentium4, not any missing instruction — and the floor is preserved,
never spoofed; moving it to a feature-set check is a maintainer decision. A
same-origin static harness (browser/) with Start/Reset/fullscreen/keyboard
capture/status/ephemeral-storage/download UI is in place; it is not bootable
until that decision lands, and nothing is published without maintainer
approval.

# Controlled interactive Mellivora/OS — Apple TV 1 experiment

The genuine full kernel enters through the existing MVATV1G1 guard, then
an opt-in controlled initialization path. It initializes the real
Mellivora CPU detection, physical memory manager, kernel allocator,
block/page cache, formats and populates a 32 MiB in-RAM HBFS live root,
mounts it, and runs a restricted interactive HB Lair console.

Commands: help, mem, ls, pwd, cd, echo, clear. These use real kernel
PMM and HBFS routines. There is no general executable launch, task
scheduler, PC BIOS/VGA, SATA/IDE probing, physical file storage,
network, installer or system-service initialization on this path.
The USB input transport is derived from the HB_Boot GPL-3.0-only
input driver at commit de399045cd686d9703aaaf4b486628890895f902.
No storage API is linked into the USB blob; only the bounded HID/IR
enumerator runs. DMA data is confined to a fixed disjoint reserved
range at 0x004D0000..0x00500000. A physical candidate admits only
recognized Intel ICH7 UHCI companions; PIIX input is gated separately
by ATV1_QEMU_INPUT. No EHCI routing changes. Up/down select safe
command presets; Play/Select submits; tested keyboard only.

The controlled raw and retry ATA paths refuse every device except
the fixed RAM slot and 32 MiB bounds. CMOS-derived timestamps are
deliberately replaced by a fixed placeholder. No physical hardware
qualification or drive passthrough is performed.

## Build and test

From a fresh isolated Apple TV branch checkout, build for emulator only:

```sh
make -j2 KERNEL_DEFINES='-DATV1_HANDOFF_PROBE=1 -DATV1_CONTROLLED_INIT=1 -DATV1_QEMU_INPUT=1' kernel.bin live.arc
python3 Experiment/AppleTV1/preflight.py kernel.bin live.arc
python3 Experiment/AppleTV1/boot/controlled/qualify_hb_boot.py /path/to/HB_Boot mellivora kernel.bin live.arc
```

Use a fresh build when switching kernel defines (the heavyweight root
Makefile does not track changed definitions across all outputs).
The qualification helper expects HB_Boot built at de39904 or compatible,
attaches only a generated read-only catalog USB image, and verifies
the real kernel's phase, live root, commands, HDMI pixels, and unchanged
fixture. It does not reproduce Apple firmware or the NVIDIA GPU.
Do not deploy the QEMU-input kernel on real hardware. A separately
built controlled candidate without ATV1_QEMU_INPUT remains unqualified.

## Qualification — 2026-12-26

Acer QEMU, HB_Boot `de39904`, synthetic firmware framebuffer, generated
read-only USB catalog and virtual USB keyboard only (no NIC, no physical
disk passthrough). The kernel first formatted the RAM device but hit an
IRQ after the shared `cd` routine enabled interrupts. The Apple TV-only
conditional now keeps IF clear when changing directories; ordinary builds
retain their original instructions.

The rebuilt kernel and matching MVAR passed preflight (316 entries: 311
files and 5 directories), tagged handoff, actual RAM allocator initialization,
HBFS v4 formatting, population and mount, then the real interactive `Lair:/>`
prompt. Keyboard tests passed `help`, `mem` (32,326 free pages), `ls` (53
root entries, including `boot`), `cd /boot`, `pwd`, `echo honey badger`, and
refusal of `install`. Actual HDMI framebuffer pixels were verified and
the entire read-only USB fixture was unchanged. Test exit status 0.

Tested QEMU kernel: 3,096,048 bytes, SHA-256
`318fc170011df51b89606539519039febc5c71cd19e39bed26bc03fc8dc8b0b7`.
Matching live archive: 11,228,280 bytes, SHA-256
`f86da668596462694d654f95a241abc0f5bb64c224824f22d122a386b27a6cbc`.

This establishes the interactive runtime in emulation, not physical Apple
TV qualification. The restricted command set is intentionally not the full
Mellivora scheduler/runtime. Actual USB/IR and firmware framebuffer behavior,
including rejection of undersized framebuffers, must be validated before
physical deployment. No disk or rescue-media changes were made.

## Relocatable RAM root (G2 contract)

The physical Apple TV rescue kernel reported a reserved range
0x025B0000..0x02600FFF, overlapping the original 20..52 MiB root.
The new MVATV1G2 guard permits a page-aligned 32 MiB RAM root at or
above 20 MiB, rejects scratch overlap, and requires the EFI-derived
E820 projection to reserve the entire root with no usable overlap.
The ATA routines compare the RAM device against the validated
boot-info root, still refuse all physical drives, and retain the
32 MiB bound. PMM respects the projected E820 exclusions.

HB_Boot's current planner selects the first sufficient conventional
extent, projects the memory hole and root as reserved, and refuses G1
kernels if the root moved. This is not an assertion that the Linux
reservation is a firmware reservation; actual EFI data governs the
native plan. With the conservative synthetic hole, the G2 full
kernel/archive booted through HB_Boot, formatted/mounted RAM HBFS,
accepted USB keyboard commands, verified framebuffer output, and
left the read-only fixture unchanged. No physical handoff yet.

Tested kernel SHA-256:
779ca2c13a5e903e583a7fbe39bfff7129b75f1574ec987a78fffb827723b1b5
Matching MVAR SHA-256:
4cd95dc613394ee268cf4e48c170962bc747601c8d9388add41c270e694efe6b

## G3 HDMI console

Physical G3 RAM boot reached Lair and listed HBFS files on December 26, 2026 (original G3 build). The new G3-only console sizes its viewport from the guarded framebuffer, scales original 5x7 glyphs 2x/3x/4x, supports lowercase and punctuation, and scrolls within the visible rectangle without touching pitch padding or the entry marker. Directory listing adapts to available columns. New build and physical qualification pending; retain the known-good G3 image.

Console qualification: Acer diskless QEMU, HB_Boot test commit d455a65, 1280x720 (69x28) and 640x480 (50x28). Both passed kernel handoff, USB help/mem/ls, install refusal, startup banner, bottom-row scrolling, unchanged marker and pitch padding, and clear/reset. Kernel SHA256 59199f9ca30595f046adbbbe034cbc7a7c089d333107d408cfd0eaa5dcddd63f; physical Mach-O SHA256 1f9c63de5f4e2d78ac7c92bd348e076815198ea45979d8adce2d82a50daa7e0f. New console still requires physical HDMI qualification.

## G3 RAM shell expansion

Adds sysinfo/ver, df, stat, mkdir, touch, write NAME TEXT, cat/type, cp/copy and rm/del. New local names are 1-63 characters; no path/wildcard expansion, overwrite, directory deletion or executable launch. New file data is volatile HBFS text, and physical ATA remains gated. Reads limited to 64 KiB and cat output to 4 KiB. Acer diskless QEMU confirmed creation, navigation, exact readback and size, copy and deletion, invalid names and overwrite refusal, directory deletion refusal, install/run refusal, and successful return to Lair. Physical testing pending. Mach-O SHA256: 7b83ebf700cbc671e0ca3f1b5813d834fa529020b50f41cbc4bb9889c1915c10.

### G3 foreground process and USB mouse experiment

The controlled RAM boot can execute bundled position-independent IA-32 demos (`run hello`, `run args TEXT`, `run probe`, `run fault`) in a bounded ring-3 segment with a dedicated TSS kernel stack and INT 0x80 syscall gate. `ps` shows the most recent PID. The small syscall ABI includes bounded console output, arguments, keyboard polling, cooperative yield, console clear, mouse state and exit. Other calls are rejected; user faults return to the shell and process memory is scrubbed. No physical storage is accessed. This is not a general executable loader, preemptive scheduler or complete isolation boundary; only bundled trusted demos are enabled. `mouse` reports clamped framebuffer coordinates and button bits, without a graphical cursor. Acer QEMU qualification exercised native execution, rejected pointer/syscall probes, fault recovery, live keyboard/mouse and RAM file regression; hardware qualification is pending.

### G3 HBFS executables and cooperative tasks

Hardware baseline (2026-12-26): maintainer photos and confirmation show native ring-3 hello/args/probe/fault recovery, keyboard, and mouse movement/buttons after cold boot. Hot-plug is not qualified.

New experiment: `mkapps` creates five executable entries in the current RAM HBFS directory without replacing existing names. `run hello.hbx` loads actual bytes from HBFS, not the built-in application table; `run args.hbx TEXT` passes arguments. HBX1 is an eight-byte header (ASCII HBX1, little-endian payload byte length), then position-independent integer-only IA-32 code with entry at offset zero. Require FTYPE_EXEC, inline unflagged storage, exact size/block count and at most 64 KiB including header; refuse other formats. The older bundled demos remain compatible. `pair taska.hbx taskb.hbx` starts two independent 512 KiB segmented user contexts within the existing reserved 1 MiB program window, round-robin on SYS_YIELD. Exit/fault scrubs just the affected slot and resumes its partner. `ps` reports last PID and cumulative context switches. No preemption, background shell jobs, FPU/SIMD context switching, paging or untrusted programs; a non-yielding app can hang the session. Only trusted integer-only HBX demo workloads are qualified. The RAM disk gate and old disk restrictions are unchanged.

Acer diskless QEMU passed mouse-only two-click resident boot, original syscall/fault tests, actual HBFS read/execute, argument readback, exact A/B/A/B/A/B order with seven switches and two zero-status exits, peer fault recovery, text-file execution refusal and RAM filesystem/USB regression. Physical qualification still pending. Physical Mach-O SHA256: 7bbcfce895873b8b080cfe5446c786372b49021cff03e195fa0b5f4563838dad.

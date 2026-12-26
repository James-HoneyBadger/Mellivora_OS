# Guarded Mellivora kernel handoff

This stage extends the independently built first-generation Apple TV Mach-O
loader. It transfers to a **real Mellivora kernel built with an entry guard**,
not to the stock BIOS kernel. The guard deliberately halts before the normal
hardware and storage initialization. This is an end-to-end entry milestone,
not an interactive or storage-qualified Apple TV OS.

## Build and qualify in a disposable worktree

Use a clean checkout of `experiment/apple-tv-1` (never a release checkout).
The normal root build does not set the Apple TV define. Do not reuse kernel
build outputs across different `KERNEL_DEFINES` values.

```sh
# From a fresh Apple TV branch checkout with the existing Mellivora toolchain:
make KERNEL_DEFINES=-DATV1_HANDOFF_PROBE=1 kernel.bin live.arc
make -C Experiment/AppleTV1/boot check check-handoff
make -C Experiment/AppleTV1/boot handoff \
  KERNEL="$PWD/kernel.bin" ARCHIVE="$PWD/live.arc"
file Experiment/AppleTV1/boot/build/mach_kernel.handoff
sha256sum Experiment/AppleTV1/boot/build/mach_kernel.handoff
python3 Experiment/AppleTV1/boot/handoff/qemu_smoke.py \
  Experiment/AppleTV1/boot/build/mach_kernel.handoff
```

The original `build/mach_kernel` remains the default HDMI-only probe;
the separate `build/mach_kernel.handoff` is the guarded transfer candidate.
No release artifacts are replaced. The smoke test boots a synthetic firmware
environment in a diskless QEMU PC; it is **not** an Apple EFI or GPU emulator.
Never deploy a synthetic test fixture or an unqualified candidate to hardware.

## Handoff contract

1. The loader validates the documented version-1/revision-4 IA-32 boot
   arguments, video bounds, protected mode with paging disabled, and
   kernel/EFI-map metadata. The packaging tool requires the guarded entry
   signature and verifies the MVAR archive CRC and embedded kernel match.
   The loader also verifies both complete embedded payload CRCs at runtime.
   These are corruption checks, not signatures/authentication.
2. Parse EFI descriptors with bounded count/stride, 64-bit checked
   page arithmetic, sorting and overlap refusal. Only conventional,
   non-runtime RAM is reported as usable. Generic boot-service, reserved,
   MMIO and runtime memory stays unavailable. The existing fixed
   1–52 MiB live window must be covered by safe RAM or the exact loader
   image that will be replaced; if firmware metadata overlaps that window
   or any page is unavailable, stop. Preserve the boot argument/device tree,
   memory-map and system-table pages, even if nominally conventional.
3. Find page-aligned conventional scratch above 52 MiB, with a full copy
   of the relocatable thunk, stack, boot-info record, E820 table, kernel
   and archive. Reserve the whole scratch allocation in the E820 map.
   Require at least 16 MiB of remaining allocatable conventional RAM.
4. Enter the copied position-independent thunk before overwriting the
   1 MiB loader. Copy the kernel and archive to their fixed destinations,
   write the live boot-info record, install a new flat GDT, and make a
   far jump with CS=0x08, data selectors=0x10, interrupts disabled and DF
   clear. EAX contains ATV1 and ESI points at the high boot-info record.
5. The kernel guard independently checks the platform marker, selectors,
   stack, live layout, scratch map, archive magic and framebuffer bounds.
   It writes V1OK to the acknowledgement field and paints an eight-row
   green stripe in the upper margin, then halts without PIT, PS/2, VGA,
   PCI, ATA, AHCI, filesystem, EFI service or installer initialization.

| Physical address/range | Meaning |
|---|---|
| 0x00100000–0x00500000 | Kernel image, up to 4 MiB |
| 0x00500000–0x00800000 | Existing kernel/program/allocator reserved region |
| 0x007E0000–0x007F0000 | Reserved high stack for Apple TV guard |
| 0x007F0000 | Apple TV boot-info block (80 bytes; first 44 match live ABI offsets) |
| 0x007F0044 | Reply word V1OK (0x4B4F3156) |
| 0x00800000–0x01400000 | MVAR archive, up to 12 MiB |
| 0x01400000–0x03400000 | 32 MiB intended RAM HBFS root (not formatted yet) |
| selected above 0x03400000 | Trampoline, E820, stack and payload staging, reserved |

The high boot-info location intentionally avoids touching the first page of
memory (IVT/BDA, not necessarily available on EFI). The standard BIOS build
retains all of its original boot-info addresses and stack. The guard does
not yet consume the archive or initialize the filesystem.

## Verification and limitations

- Host tests cover valid unsorted descriptors, overlap/overflow/hole
  rejection, runtime and unknown/reserved areas, protected data, scratch
  skipping and E820 bounds. Payload tests reject ordinary kernels, corrupt
  archives and mismatched kernel/archive pairs.
- The original HDMI probe still builds and passes its existing tests.
- Locally built a 2.33 MiB Mach-O using a synthetic tagged payload to verify
  the packager's large-payload path, ELF segments, no unresolved symbols
  or relocations, and the copied thunk's machine code. It is not a real
  kernel or a hardware test artifact.
- Real firmware may allocate boot metadata within the fixed live windows
  or reject the larger Mach-O, and the display aperture and flat physical
  mapping are still unverified. Fail closed rather than overwrite a firmware
  allocation. First collect the HDMI-only probe screen on the A1218.
- The map is deliberately conservative: it does not reclaim all EFI
  boot-service allocations or consume ACPI/SMBIOS/device tree data. Native
  PCI/interrupt routing, HID, kernel console, and HBFS initialization remain
  separate qualification work. No physical disk writes are intended or
  implemented by this stage.

No Apple firmware, images, or third-party binaries are bundled.

## Acer qualification — 2026-12-26

Source commit: `72c0946c816237d74848aeaf5f2bbb76f7308390`. A fresh isolated branch checkout was
built at low priority with the stock Mellivora GNU/NASM toolchain and the
explicit guard define. No existing qualification worktree, internal Apple
TV drive or release image was modified.

| Artifact | Bytes | SHA-256 |
|---|---:|---|
| Guarded full `kernel.bin` | 3,030,512 | `7e59b160882d7b88ecc7ce81f21a65443bff8b66cdbc94b60f01e374a9247781` |
| `live.arc` (311 files, 5 directories) | 11,162,744 | `31b82f3b1a2d88939f5bc839bf77e5eaf03a2963a91b78e55fff53bfb70f12fa` |
| `mach_kernel.handoff` | 14,233,600 | `e1071edb84d5e8549ebc3e5355585478da1d9ed48f79a649769779434c7ac6ec` |

Results:

- `make KERNEL_DEFINES=-DATV1_HANDOFF_PROBE=1 kernel.bin live.arc`: PASS.
- `make -C Experiment/AppleTV1/boot clean check check-handoff`: PASS.
- `make -C Experiment/AppleTV1/boot handoff KERNEL=... ARCHIVE=...`: PASS.
- First ran the exact 507-byte NASM guard alone using a test archive: QEMU
  guard acknowledgement, framebuffer marker and archive magic passed.
- Repeated the diskless QEMU smoke with the **full** guarded kernel, real
  matching 311-file live archive, and 14,233,600-byte Mach-O. The complete
  trampoline reached the native kernel entry, `V1OK` was present at
  0x007F0044, the green stripe was verified through guest physical memory,
  the live flag and archive magic matched, and the process exited zero.
- Local planner ASan/UBSan run passed (leak detection disabled in the
  executor; no LeakSanitizer qualification claimed).

The QEMU run used a synthetic firmware handoff and RAM-backed framebuffer,
not Apple firmware or a physical HDMI capture. Normal BIOS release CI was
not run, and neither HB Lair nor HBFS was initialized. The device test gate
remains the HDMI-only probe and firmware map inspection before any guarded
Mach-O boot on A1218.

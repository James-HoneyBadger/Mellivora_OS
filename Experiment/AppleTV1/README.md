# Mellivora/OS on Apple TV (first generation)

Experimental native 32-bit x86 bring-up for AppleTV1,1 (A1218, 2007).
Baseline: Mellivora/OS 16.0.1 source at `cdd6d5a89f09568b7b56615394e4c057dda99279`.
A static i386 EFI/Mach-O entry probe now builds and passes host tests; it has
not been booted on the real Apple TV. The [guarded kernel handoff](boot/handoff/README.md)
now stages a real kernel/archive and relocates away from 1 MiB before transfer.
See also [boot probe](boot/README.md).
Nothing in this directory changes the normal
BIOS build, installer, release or machine profiles.

## Hardware and feasibility

- Intel Pentium M (Dothan, 1 GHz), 256 MiB RAM, 40/160 GB disk.
- NVIDIA GeForce Go 7300; HDMI/component video, USB 2.0 service port,
  Ethernet and IR receiver. Collect actual device IDs and firmware revision
  from the test unit before making driver assumptions.
- `kernel/cpu.inc:cpu_require_pentium4` tests FXSR, SSE, SSE2 and CMOV, not a
  NetBurst family ID. Dothan is a plausible candidate; qualify the actual
  instruction stream and CPUID rather than weakening the gate.
- The stock Apple TV uses a restrictive 32-bit Apple EFI boot path, not the
  PC BIOS/El Torito chain used by `boot.asm`, `stage2.asm` and
  `install/boot/liveboot.asm`. A normal Mellivora ISO or raw image is **not**
  an Apple TV boot medium.

## First milestone: USB-initiated RAM-only shell

Keep the original drive and firmware intact. Use a disposable USB stick and
the device owner's locally obtained Apple boot files. Do not commit or
redistribute Apple's binaries. No automatic installer or physical disk
writes; keep all physical block devices inaccessible for the first kernel
probe and verify this with a disk-image sentinel in emulation.

1. Validate the existing live payload from `make live` using
   `python3 Experiment/AppleTV1/preflight.py kernel.bin live.arc`.
   This reads regular files only, checks the existing size windows, MVAR
   CRC-32C and the matching embedded kernel, and prints SHA-256 hashes.
   It is not an EFI packager or a boot qualification.
2. The separate, write-free [IA-32 entry probe](boot/README.md) now builds
   a static Mach-O kernel and decodes boot parameters. Test its HDMI marker
   on the actual Apple TV; verify the EFI memory-map metadata and framebuffer
   geometry before trying the full kernel.
   Do not assume BIOS interrupts, VGA text mode, a COM1 port or a generic
   removable-media EFI executable will work.
3. The [guarded IA-32 adapter](boot/handoff/README.md) now translates EFI
   descriptors, verifies fixed RAM windows, selects a separate scratch region,
   reserves it in E820, copies both payloads, sets flat protected-mode selectors,
   and transfers to the actual Mellivora kernel at 0x00100000. A build-time
   guard acknowledges entry and halts before legacy device initialization.
   The Apple TV guard uses a high boot-info page rather than the BIOS IVT/BDA.
4. The initial probe includes a pitch-aware 32-bit framebuffer text console
   tested with 480p and 720p memory buffers. Confirm its actual pixel format
   and GPU aperture on hardware. Then integrate the renderer into the kernel
   and audit direct VGA and VBE/BIOS dependencies, including error paths.
5. Start a RAM-only HBFS root using the existing live archive. Adapt platform
   initialization so absent PS/2, serial, unsupported PCI devices and timers
   cannot hang. Qualify USB HID input on the actual controllers; the current
   EHCI code supports a directly connected boot keyboard, not hubs or storage.
6. Reach HB Lair over HDMI, run `help`, `sysinfo`, list the RAM root, execute a
   native program, and reboot repeatedly. Ethernet, audio, IR and persistent
   storage are later work. A native disk installer is a separate milestone.

### Existing live handoff

The source of truth is `kernel.asm` and `install/boot/liveboot.asm`.
All addresses below are physical; ranges are half-open. The firmware map
must be validated and normalized into the existing 24-byte E820 record
format; never fabricate RAM based only on the advertised 256 MiB.

| Range / address | Purpose |
| --- | --- |
| 0x00000500–0x00000525 | boot-info block (boot drive, map count/pointer, live flag, archive base/size, RAM root base/sectors, kernel size, boot mode) |
| 0x00000528 | existing live-loader archive header diagnostic |
| 0x0009FC00 | existing kernel stack top; verify or adapt before handoff |
| 0x00100000–0x00500000 | kernel image, maximum 4 MiB |
| 0x00500000–0x00800000 | program window and kernel allocator metadata |
| 0x00800000–0x01400000 | MVAR archive, maximum 12 MiB |
| 0x01400000–0x03400000 | 32 MiB live HBFS RAM root (65,536 sectors) |

Preserve reserved ranges when translating the memory map; in particular,
archive and RAM root must not be allocated by PMM. Start with
`BOOTINFO_LIVE=1`, normal shell boot mode (0), and a checked map pointer.
The existing live boot path formats RAM, but PCI/disk initialization and
installer entry points must still be audited and explicitly blocked from
physical writes in the Apple TV build.

## Qualification gates

- Host preflight tests: `python3 -m unittest discover -s Experiment/AppleTV1 -p 'test_*.py'`.
- Build a normal 16.x live image and run existing strict BIOS regressions
  unchanged. Repeat relevant boot tests with 256 MiB and a Dothan-like CPUID
  model (only a CPU/RAM approximation, not Apple TV emulation).
- Exercise handoff validation with malformed maps, bad payload checksums,
  overlapping segments and missing/invalid framebuffer data.
- Demonstrate a visible entry marker on the real device via USB; power down,
  remove USB and confirm stock boot. No drive modification.
- Demonstrate interactive HDMI shell via USB keyboard. Record device model,
  firmware, exact build SHA, image hashes and boot results; no "supported"
  or release claim until physical qualification.

## Hardware to have ready

Silver A1218 Apple TV with stock drive intact, power lead, HDMI display,
disposable USB flash drive, wired USB keyboard, and optionally a powered
hub for firmware-stage testing. A hub is not assumed supported by
Mellivora. Make a verified backup of the original drive/boot files before
any experiments; use an isolated x86 build host and disposable VM disks.

## References

- [Apple model identification](https://support.apple.com/en-us/101605)
- [Original Apple TV specifications](https://everymac.com/systems/apple/apple-tv/specs/apple-tv-itv-specs.html)
- [Apple TV EFI and Linux notes](https://www.t2linux.com/hardware/desktop/Apple/TV/)
- [Community Mach-O-based Linux loader](https://github.com/DistroHopper39B/atv-linux-loader)
- [Mellivora live design](../../docs/LIVE_INSTALL_DESIGN.md)

These are research references, not bundled dependencies or evidence of a
Mellivora boot. Initial host tests use synthetic payloads, not hardware.

Preparation evidence (2026-12-26): all nine host unit tests passed under
Python 3.12. No NASM/QEMU toolchain was available in the preparation workspace;
no full image build, EFI launch, or physical hardware test was performed.

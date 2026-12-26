# Apple TV 1 EFI entry and HDMI console probe

This is the first bare-metal stage of the Mellivora/OS AppleTV1,1 port.
Apple's first-generation boot firmware starts its own `boot.efi`;
`boot.efi` can then load a static i386 Mach-O kernel. This probe produces
that kernel (`mach_kernel`), not a PC BIOS boot sector or a generic EFI
application. It does not contain Apple's firmware or an OS installer.

## Build and check

On Linux/x86 with Python 3, Make, GCC with 32-bit freestanding compilation,
and GNU binutils capable of linking `elf_i386`:

```sh
make -C Experiment/AppleTV1/boot clean check
file Experiment/AppleTV1/boot/build/mach_kernel
sha256sum Experiment/AppleTV1/boot/build/mach_kernel
```

The generated file is local to the ignored `build/` directory. The code
does not require a Darwin SDK, Apple linker, or external runtime library.
An i686 GNU cross toolchain can be selected with `CC` and `LD`;
`HOST_CC` is the native test compiler. Other host configurations have not
been qualified.

## What it does

- A static ELF32 build is packaged deterministically as an i386 Mach-O
  with RX text and RW data/stack segments and an `LC_UNIXTHREAD` entry.
- IA-32 entry disables interrupts, clears DF, adopts a private 16 KiB
  stack, preserves the boot-arguments pointer passed in EAX, and calls C.
- The handoff parser accepts the documented Darwin-era version 1,
  revision 4, 32-bit ABI. It reports the firmware-provided memory map
  address, length and descriptor stride; these are metadata checks only.
- The framebuffer renderer checks address arithmetic, pixel depth,
  dimensions, pitch and byte capacity before drawing. It only attempts
  the 32-bit XRGB-style layout and refuses a base within the nominal
  256 MiB RAM window. It draws scaled text, clears, wraps, scrolls, and
  provides a small margin for TV overscan. It does not write row padding.
- The probe displays `MELLIVORA/OS`, `APPLE TV 1 - EFI ENTRY OK`, video
  and map metadata, then halts. There are no EFI service calls, disk
  reads/writes, VGA I/O, GPU register writes, or firmware modifications.

The expected initial output is diagnostic text, not the HB Lair shell.
A blank screen may mean boot-argument incompatibility, unexpected
framebuffer geometry, no mapped GPU aperture, or that firmware never
started the Mach-O. The physical firmware pointer and MMIO mapping
cannot be proven by a host test. The renderer has no GPU mode-setting
support.

## Physical test (not yet qualified)

The next physical test is USB-only and must leave the original Apple TV
disk untouched. Have a verified backup of its original `boot.efi` and
installation first, use an expendable Apple TV recovery-type USB
partition, and stage:

- the device owner's original compatible `boot.efi`;
- this build's `mach_kernel`;
- the provided `com.apple.Boot.plist` (verbose flag);
- any locally obtained compatible dummy kernel extension required by
  that firmware (see the community loader documentation).

No Apple files or third-party extension binaries are supplied or
redistributed here. Do not write this Mach-O directly to a raw disk.
The probe provides no installation or automatic USB formatting tool.
Before a real boot, review the media and verify that the correct
disposable device is selected. Disconnect power before removing media
after the halted probe. Record the screen, firmware version, build SHA,
and hash; confirm the original OS still starts without the USB.

## Next steps

The isolated [guarded kernel handoff](handoff/README.md) is now implemented.
The HDMI-only probe remains the default and should be tried first on hardware.

1. Confirm the Mach-O format and the documented EAX entry contract on the
   real device. Verify the colors, pitch, aperture, and HDMI mode.
2. Translate the actual EFI descriptors into a bounded E820-style map
   with an explicit reservation policy. Preserve firmware, framebuffer,
   loader/stack, archive and RAM root regions.
3. Solve the address collision: the current probe loads at 1 MiB, the
   same address as the Mellivora kernel. Relocate the handoff code/stack
   to a verified safe range before loading the kernel there.
4. Integrate the framebuffer console behind an Apple TV-specific boot
   path and replace its early VGA-dependent diagnostics. Qualify USB
   input and the RAM-only HBFS boot; keep physical storage disabled.

## Verification (2026-12-26)

- GCC 14.2.0 / GNU ld 2.44 / Python 3.12.16: clean i386 build passed.
- `file`: Mach-O i386 executable, NOUNDEFS; ELF had no relocations or
  undefined symbols. Disassembly verified EAX argument transfer and
  private stack initialization.
- Native C test: synthetic ABI rejection, framebuffer guards/padding,
  clear, glyph, wrap, scroll, backspace, one-row mode, and complete
  diagnostic rendering at 480p and 720p passed.
- ASan and UBSan test passed with leak detection disabled because this
  execution environment does not support LeakSanitizer.
- Five Mach-O/boot plist tests and nine existing live-payload preflight
  tests passed.
- Built probe: 24,576 bytes; SHA-256
  `a32b99107f959273a879cba7b78bde2ab810f87bd11ae0e94c6cbcb4567a6975`.
- No emulator or Apple TV firmware/hardware execution was performed.
  Existing release CI and the full BIOS kernel build were not run here.

## Interface references

- [Apple XNU-era boot argument ABI (Tiger)](https://github.com/apple-oss-distributions/xnu/blob/xnu-792.25.20/pexpert/pexpert/i386/boot.h)
- [Community Apple TV Linux loader](https://github.com/DistroHopper39B/atv-linux-loader)
- [Apple TV boot documentation](https://github.com/macbian-admin/appletv1-boot-documentation)
- [32-bit Mach-O load command and thread state layout](https://seriot.ch/texts/hello_macho/hello_macho.pdf)

These are interface references only. The probe, packaging code and
diagnostic glyphs are independent Mellivora/OS implementations.

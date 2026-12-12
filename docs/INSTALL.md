# Mellivora OS — Installation & Build Guide

## Overview

Mellivora OS is a bare-metal, from-scratch 32-bit protected-mode operating
system built from NASM assembly and freestanding C. It targets BIOS-bootable
x86 hardware; the primary qualification environment is QEMU. Physical compatibility is not established for every target.

This guide covers everything you need to build, run, and test the OS.

---

## Prerequisites

### Required Tools

| Tool | Version | Purpose |
| ------ | --------- | --------- |
| **NASM** | 2.15+ | Netwide Assembler — assembles all `.asm` sources |
| **C compiler** | any 32-bit capable | Builds the freestanding kernel module and the C user programs; `tools/find_c_toolchain.sh` proves the candidate by reading the object header back |
| **GNU Make** | 4.0+ | Build orchestration |
| **QEMU** | 6.0+ | `qemu-system-x86_64` — runs the Pentium 4 machine described in `tools/machine_profiles.py` |
| **Python 3** | 3.10+ recommended | Runs `populate.py` to populate the filesystem |
| **dd** | any | Disk image construction (standard on Linux/macOS) |

### Installing on Debian/Ubuntu

```bash
sudo apt update
sudo apt install nasm qemu-system-x86 make python3 clang lld binutils
```

`clang` from the distribution targets `i386-elf` without multilib; if you
prefer GCC on an x86 host, `gcc-multilib` works, and on an ARM host only a
cross compiler such as `i686-elf-gcc` will. Run `make check-toolchain` to see
which candidates the probe accepted.

### Installing on Fedora/RHEL

```bash
sudo dnf install nasm qemu-system-x86 make python3 clang lld binutils
```

### Installing on Arch Linux

```bash
sudo pacman -S nasm qemu-full make python clang lld binutils
```

### Linux Host Architectures

Mellivora is a BIOS-booted 32-bit Pentium 4 guest. On an x86_64 Linux host, run it with QEMU
or boot it on compatible hardware. On an ARM64/aarch64 Linux host, run it under
QEMU's x86 system emulator; QEMU translates the guest instructions in software,
so performance is typically slower. ARM hardware cannot boot Mellivora natively.

#### Install a packaged emulator

Use the distribution's x86 system-emulation package, not an ARM-only QEMU target:

```bash
# Debian/Ubuntu, including ARM64
sudo apt update
sudo apt install qemu-system-x86

# Arch Linux x86_64
sudo pacman -Syu qemu-full
```

On Arch Linux ARM, pacman may report that `qemu-system-x86` requires firmware packages that are unavailable in the enabled repositories. A full sync does not fix dependencies absent from those repositories. Do not skip the package, force-install it with `--nodeps`, or install x86_64 host packages on ARM. The normal `make run` path is BIOS boot and needs only the emulator. Build QEMU on the ARM host instead.

The Makefile searches for `qemu-system-x86_64`, then `qemu-system-i386`, then `~/.local/bin/qemu-system-x86_64`; it also supports the VS Code Flatpak host launcher. On ARM, host audio defaults to `none`; on other hosts the existing PulseAudio default is retained. Set `QEMU` or `QEMU_AUDIO_BACKEND` explicitly to override these choices.

#### Build QEMU from source

Install the native build dependencies for your host distribution:

```bash
# Debian/Ubuntu
sudo apt install build-essential git python3 pkg-config ninja-build \
  libglib2.0-dev libpixman-1-dev libslirp-dev

# Fedora
sudo dnf install gcc gcc-c++ git make python3 pkgconf-pkg-config ninja-build \
  glib2-devel pixman-devel libslirp-devel

# Arch Linux / Arch Linux ARM
sudo pacman -S --needed base-devel git python pkgconf glib2 pixman libslirp ninja
```

Then build only the x86 system emulator. These commands build QEMU for the current host (including ARM) while enabling x86 guests:

```bash
mkdir -p ~/src
cd ~/src
git clone https://gitlab.com/qemu-project/qemu.git
cd qemu
mkdir build
cd build
../configure --prefix="$HOME/.local" --target-list=x86_64-softmmu
make -j"$(nproc)"
make install
```

QEMU's source tree provides the default x86 BIOS firmware used by `make run`. After installation, the Makefile discovers the local binary automatically:

```bash
cd /path/to/Mellivora_OS
make run
```

If auto-detection does not find it, or you want to choose a particular backend, use:

```bash
make run QEMU="$HOME/.local/bin/qemu-system-x86_64" QEMU_AUDIO_BACKEND=none
```

`x86_64-softmmu` supports this 32-bit x86 guest. The host QEMU binary is still ARM-native; only the guest is x86-emulated.

### Installing on macOS (Homebrew)

```bash
brew install nasm qemu make python3 llvm
```

> **Note:** On macOS, `dd` and `hdiutil` are pre-installed. You may need to use `gmake`
> instead of `make` if the system `make` is too old.

### Optional ISO-building tools on Linux

To build `mellivora.iso` on Linux, install one of the following:

```bash
# Debian/Ubuntu
sudo apt install xorriso

# Fedora
sudo dnf install xorriso

# Arch
sudo pacman -S xorriso
```

### Installing on Windows

Use WSL2 (Windows Subsystem for Linux) with an Ubuntu distribution, then follow the
Debian/Ubuntu instructions above. Native Windows builds are not supported.

---

## Building Mellivora OS

### Quick Start

```bash
git clone https://github.com/James-HoneyBadger/Mellivora_OS.git
cd Mellivora_OS
make full
```

This single command:

1. Assembles the boot sector (`boot.asm` → `boot.bin`, 512 bytes)
2. Assembles the Stage 2 loader (`stage2.asm` → `stage2.bin`, ≤16 KB)
3. Assembles the kernel (`kernel.asm` → `kernel.bin`)
4. Creates a 2 GB raw disk image (`mellivora.img`)
5. Writes boot sector, Stage 2, and kernel to the image
6. Assembles all user-space assembly programs in `programs/` into flat binaries
7. Runs `populate.py` to create subdirectories and write the current file set into HBFS (generated programs + 46 samples + docs)

### Build Targets

| Target | Command | Description |
| -------- | --------- | ------------- |
| **OS image (32-bit)** | `make` or `make all` | Build boot + Stage 2 + kernel, create disk image |
| **Programs** | `make programs` | Assemble all programs in `programs/` |
| **Populate** | `make populate` | Write files and programs into the disk image |
| **Full build** | `make full` | All of the above in order |
| **Bootable ISO** | `make iso` | Create `mellivora.iso` with install docs and user guide included |
| **Clean** | `make clean` | Remove all generated files (`.bin`, `.lst`, `.img`, `.iso`) |
| **Sizes** | `make sizes` | Show component sizes |
| **Run** | `make run` | Launch the 32-bit image in QEMU (the default tree) |
| **Run (32-bit)** | `make run-32` | Alias for `make run` |
| **Debug** | `make debug` | Launch in QEMU with monitor + debug logging |

### Build Outputs

After a successful build:

```text
mellivora.img          2 GB bootable 32-bit raw disk image (make run)
mellivora.iso          Bootable ISO media with docs and install guide
boot.bin               512-byte MBR boot sector
stage2.bin             Stage 2 loader (≤16 KB)
kernel.bin             32-bit protected-mode kernel
programs/*.bin         Compiled user programs (current assembly program set)
*.lst                  Assembly listing files (useful for debugging)
```

### Creating the Installer Disc

```bash
make iso                  # mellivora.iso, 256 MB payload
make iso ISO_IMAGE_MB=64  # smaller payload, quicker to copy
make iso-verify           # show and validate the El Torito record
make iso-check            # structure check of the ISO (no QEMU)
```

Changing `ISO_IMAGE_MB` rebuilds the payload image: `populate.py` derives the
HBFS block count from the file's size, so a 64 MB disc is a different volume,
not a truncated 256 MB one.

`mellivora.iso` is an **installer**, not a live CD. It boots a 2 KB real-mode
loader that reads the installer from the CD; the installer lists the BIOS hard
disks, asks which one to use, and writes `MELLIVORA.IMG` to it sector by
sector. The installed disk then boots Mellivora on its own.

The disc contains:

```text
MELLIVORA.IMG         the disk image the installer writes (ISO_IMAGE_MB)
boot/installer.bin    El Torito boot image: stage1 stub + installer payload
README.txt            what to expect when the disc boots
docs/*.md             the documentation set
```

The payload image is built by `populate.py` at exactly `ISO_IMAGE_MB`, so the
HBFS block count always matches the file - a 64 MB disc is as valid as a
256 MB one. Extra space on the target disk is left untouched.

See [install/README.md](../install/README.md) for how the installer works and
the known limits (BIOS only, CD/DVD boot, fixed filesystem size).

### The Live Disc

`mellivora-live.iso` boots the real system from the optical disc with no hard
disk: the loader copies a file-level archive into RAM, the kernel formats the
RAM root and populates it file by file, and the shell, programs and installer
run from RAM. Nothing on an attached disk is written until you choose to
install. The boot menu offers **Try**, **Install**, **System Diagnostics** and
**Boot from Hard Disk**, and it waits for a choice rather than timing out.

```bash
make live-publish     # build, gate and atomically publish mellivora-live.iso
make live-status      # published hash, manifest and freshness
```

`make live-publish` runs the live, install, EHCI-keyboard and capacity gates
against the exact bytes it then publishes, and leaves the published disc
untouched if any gate fails. `make check-live`, `make check-install` and
`make check-ehci-kbd` boot a read-only copy of the published disc and never
rebuild it; `make live` refuses to overwrite a disc that has a manifest, so a
qualified artifact cannot be replaced by accident. See [LIVE_INSTALL_DESIGN.md](LIVE_INSTALL_DESIGN.md) and
[LIVE_ISO_LIFECYCLE.md](LIVE_ISO_LIFECYCLE.md).

To build a disc whose bytes are reproducible (the same sources always produce
the same sha256), set the standard `SOURCE_DATE_EPOCH`:

```bash
SOURCE_DATE_EPOCH=$(git log -1 --format=%ct) make iso
```

Without it, `build_iso.sh` lets xorriso stamp the volume with the current
time, so two builds differ even when their contents do not.

### Expected Warnings

NASM will produce warnings like:

```text
kernel.asm:NNNN: warning: uninitialized space declared in .text section: zeroing
```

These are **normal and harmless**. They occur because Mellivora uses flat binary format
(`-f bin`) and declares BSS variables with `resb`/`resd` — NASM notes that it's zeroing
that space in the output binary.

---

## Running in QEMU

### Standard Launch

```bash
make run
```

### Booting the Installer Disc in QEMU

```bash
make run-iso                        # interactive: blank disk + the disc
install/tools/run_iso.sh --install  # unattended install, then boot check
```

`make run-iso` attaches the ISO as a CD-ROM and a blank
`mellivora-install-target.img` as an IDE disk, which is exactly what the
installer expects. Check the BIOS drive number and capacity, disconnect disks you want to preserve,
then pick the intended disk in the menu. Review the warning and type `YES` only
if the target is correct (Escape cancels before any writes). When it reports
`Installation complete.` boot the target:

```bash
qemu-system-i386 "$(python3 tools/machine_profiles.py --qemu-flags)" \
  -drive file=mellivora-install-target.img,format=raw,if=ide -boot c
```

(Quote that substitution: the CPU model string carries spaces and parentheses.)

`tests/test_iso.py --end-to-end` performs the whole cycle unattended and
asserts that the target matches the image and boots.

| Setting | Value |
| --------- | ------- |
| **CPU** | Pentium 4 (`qemu32` with CPUID family 15/model 2; see `tools/machine_profiles.py`) |
| **RAM** | 512 MB |
| **CD-ROM** | `mellivora.iso` (El Torito, BIOS boot) |
| **Disk** | blank image, at least as large as `ISO_IMAGE_MB` |
| **Boot** | CD-ROM (drive D) |

### Debug Launch

```bash
make debug
```

Adds QEMU Monitor on stdio and interrupt/reset logging. Useful monitor commands:

| Command | Description |
| --------- | ------------- |
| `info registers` | Show all CPU registers |
| `info mem` | Show memory mappings |
| `xp /16xw 0x100000` | Examine 16 dwords at kernel base |
| `quit` | Exit QEMU |

### Custom QEMU Options

The machine itself — CPU model, RAM, chipset and guest devices — is defined in
`tools/machine_profiles.py` and shared by the Makefile, the tests and the
installers, so a hand-run QEMU matches `make run`:

```bash
# one flag per line, so nothing has to be quoted by hand
mapfile -t MACHINE < <(python3 tools/machine_profiles.py --qemu-args)
qemu-system-i386 "${MACHINE[@]}" \
  -drive file=mellivora.img,format=raw,if=ide,cache=writethrough \
  -boot c -no-reboot -no-shutdown
```

`MV_PROFILE` picks a profile: `p4` (default), `p4-noapic` (the 8259 path) or
`i486` (legacy, refused at boot by the kernel's CPU floor).

Useful additional options:

| Option | Description |
| -------- | ------------- |
| `-m 256` | Increase RAM to 256 MB |
| `-serial stdio` | Route serial output (COM1) to your terminal |
| `-audiodev id=snd,driver=sdl -machine pcspk-audiodev=snd` | Enable PC speaker audio |
| `-S -s` | Start paused + enable GDB server on port 1234 |

---

## Disk Image Layout

The 2 GB raw disk image has this layout:

```text
LBA Range       Size        Content
─────────────────────────────────────────────────────────
LBA 0           512 B       Stage 1 boot sector (MBR)
LBA 1–32        16 KB       Stage 2 loader
LBA 33+         variable    32-bit kernel (sector count generated from `kernel.bin` size,
                            up to 8192 sectors / 4 MB)
LBA 8481        512 B       HBFS superblock
LBA 8482–8609   64 KB       Block allocation bitmap
LBA 8610–8865   128 KB      Root directory (32 blocks, 455 entries)
LBA 8866+       ~2 GB       Data blocks (4 KB each)
```

### On-Disk Directory Structure

The `populate.py` script creates 5 subdirectories and places the curated runtime file set (generated programs + 46 samples + docs):

```text
/
├── bin/           Utility programs (hello, edit, grep, sort, tcc, ...)
├── games/         Games (snake, tetris, galaga, pacman, mine, ...)
├── Burrows/       Burrows desktop applications
├── samples/       C, Perl, and BASIC source files (hello.c, fib.c, hello.pl, hello.bas, ...)
├── docs/           5 text files (readme, license, notes, todo, poem)
└── script.bat     Example batch script
```

---

## Writing to Real Hardware

> **⚠ WARNING:** Writing to a real disk will **destroy all data** on that disk.
> Only do this on a dedicated test machine or USB drive.

### Requirements

- Pentium 4 or later (FXSR + SSE + SSE2; a part without them is refused at boot)
- IDE or SATA disk / USB drive with BIOS legacy boot
- 512 MiB RAM recommended, matching the default QEMU test profile; lower-memory configurations require separate qualification
- PS/2 keyboard (USB works if BIOS provides PS/2 emulation)
- VGA-compatible display

There are two routes: install from the disc, or write the image directly.

#### Route 1: install from the disc (recommended)

1. Build the disc with `make iso`.
2. Boot the machine (or VM) from the CD/DVD drive.
3. Choose the target hard disk in the installer, type `YES`, and wait for
   `Installation complete.`
4. Remove the disc and boot from the hard disk.

The installer copies `MELLIVORA.IMG` byte for byte, so the result is identical
to a directly written image, and it never touches a disk you did not select.

#### Route 2: write the image directly

```bash
# Identify your target device
lsblk

# Write the image (TRIPLE-CHECK the device name!)
sudo dd if=mellivora.img of=/dev/sdX bs=1M status=progress
sync
```

"USB Boot" applies to route 2 only: the image written with `dd` starts with a
plain MBR boot sector, so a USB stick written this way boots on BIOS systems.
The installer disc itself uses 2048-byte CD sectors and should be booted as a
CD-ROM (or through a loader such as Ventoy that emulates one), not written raw
to a stick.

1. Write `mellivora.img` to a USB drive with `dd`
2. Enter BIOS setup (usually F2, DEL, or F12)
3. Enable "Legacy Boot" or "CSM" mode
4. Set the USB drive as the first boot device
5. Save and reboot

> **Note:** UEFI-only systems (no CSM) will **not** boot Mellivora — it uses a
> traditional MBR boot sector and BIOS-style boot flow.

### VirtualBox / VMware / UTM

1. Create a new **x86** VM in legacy BIOS mode
2. Attach `mellivora.iso` as the VM's optical drive
3. Attach an empty virtual hard disk **at least as large as `ISO_IMAGE_MB`**
4. Give the VM **512 MB RAM** (the default test profile)
5. Boot from the ISO, pick the virtual disk in the installer, type `YES`
6. Reboot from the hard disk

---

## Project Structure

```text
Mellivora_OS/
├── boot.asm               Stage 1 MBR boot sector (16-bit real mode)
├── stage2.asm              Stage 2 loader (A20, E820, protected mode switch)
├── kernel.asm              Kernel entry and include graph (main file + 26 include modules)
├── Makefile                Build system
├── populate.py             HBFS image populator with subdirectory support
├── CHANGELOG.md            Version history (tree version: v15.2.0)
├── README.md               Project overview
│
├── programs/               User-space assembly programs (~235 sources total)
│   ├── syscalls.inc        Shared constants and helpers
│   ├── hello.asm           ... through ...
│   └── wc.asm
│
├── samples/                C, Perl, and BASIC source files
│   ├── hello.c             ... through ...
│   ├── hello.pl            ...
│   └── hello.bas
│
├── install/                Installer disc: boot stub, payload, ISO tooling
│   ├── boot/stage1.asm     El Torito boot image (2 KB real-mode stub)
│   ├── boot/installer.asm  Installer payload: find image, pick disk, copy
│   ├── tools/build_iso.sh  Build and verify mellivora.iso
│   └── tools/run_iso.sh    Run it in QEMU (optionally unattended)
│
└── docs/                   Full documentation suite
    ├── INSTALL.md           This file
    ├── USER_GUIDE.md        Shell command reference
    ├── PROGRAMMING_GUIDE.md Writing programs for Mellivora
    ├── TECHNICAL_REFERENCE.md Architecture and internals
    ├── KNOWN_ISSUES.md      Open defects for this release
    └── TUTORIAL.md          Beginner walkthrough
```

---

## Troubleshooting

### QEMU: "No bootable device"

- Ensure `mellivora.img` exists and is not empty: `ls -la mellivora.img`
- Rebuild: `make clean && make full`

### The installer finds the image but no disk

The disc lists BIOS hard disks only. In QEMU, attach one
(`-drive file=disk.img,format=raw,if=ide`); with `make run-iso` that disk is
created for you.

### The installer refuses the disk as too small

`MELLIVORA.IMG` is `ISO_IMAGE_MB` (256 by default). Either pick a larger disk
or build a smaller disc: `make iso ISO_IMAGE_MB=64`.

### NASM label oscillation errors

The kernel is built with `-O0` (optimization disabled) to prevent NASM's multi-pass
optimizer from oscillating on near/far jump encodings. If you see "label changed during
code generation", ensure `-O0` is present in the kernel build rule in the Makefile.

### Programs don't appear in `dir`

Run `make full` (not just `make`) — this includes the populate step that writes programs
to the filesystem.

### No sound

The machine profile already wires the guest's sound device (AC'97 on `p4`) to a
host backend id; only the host backend has to be chosen. `make run` picks one for
the host, and for a hand-run QEMU:

```bash
# MV_AUDIO is the host backend: pa, alsa, coreaudio, sdl or none
MV_AUDIO=sdl python3 tools/machine_profiles.py --qemu-flags
```

### Kernel size and sector count

Kernel sector count is generated automatically from `kernel.bin` into `kernel_sectors.inc`.
Check current size with `ls -la kernel.bin`; Stage 2 reads the generated sector count at boot.

### Serial debug output

```bash
qemu-system-i386 -m 128 \
  -drive file=mellivora.img,format=raw,if=ide -boot c \
  -serial stdio
```


## Finishing a Live ISO installation

After verification, select **Shut Down** (the default). Once the machine
has stopped, disconnect the installation media and start the installed disk.
Use **Restart** only if you have already removed the media.

- UTM: stop the VM, open its settings and locate the removable CD/DVD
  drive containing the ISO. Clear/eject the image, leaving the virtual hard
  disk attached. Save the settings and start the VM.
- QEMU: eject the optical image through the monitor if available, or
  shut down and relaunch with the same virtual disk and without the ISO.
- Other VM managers: disconnect the virtual optical drive or its ISO
  in the VM's removable-media settings; do not remove the installed disk.
- Physical BIOS-compatible PC: remove the installation disc (or applicable
  boot media) before powering on again.

If the optical boot menu reappears, choose **Boot from Hard Disk**.
VM controls vary by version; the UTM workflow requires manual qualification.
On hardware without supported ACPI power-off, follow the on-screen halt
instructions and turn off the machine manually.

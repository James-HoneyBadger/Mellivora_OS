![Mellivora/OS](hb-classic-banner.svg)

# Mellivora/OS 16.0.1

<!-- hbu-portfolio-badges -->
[![Ci](https://github.com/HoneyBadgerUniverseLLC/Mellivora_OS/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/HoneyBadgerUniverseLLC/Mellivora_OS/actions/workflows/ci.yml) [![Release](https://img.shields.io/github/v/release/HoneyBadgerUniverseLLC/Mellivora_OS?include_prereleases)](https://github.com/HoneyBadgerUniverseLLC/Mellivora_OS/releases) [![License](https://img.shields.io/github/license/HoneyBadgerUniverseLLC/Mellivora_OS)](https://github.com/HoneyBadgerUniverseLLC/Mellivora_OS/blob/main/LICENSE)
<!-- /hbu-portfolio-badges -->

[Project Wiki](https://github.com/HoneyBadgerUniverseLLC/Mellivora_OS/wiki)

An independent hobby operating system for 32-bit BIOS-compatible x86 PCs,
written in assembly and freestanding C. It includes the HB Lair shell,
HBFS, programming tools, standalone graphics and native applications.
Version 16 is command-line oriented; Burrows is archived, not shipped.

[Start here: User guide](docs/USER_GUIDE.md) | [Technical guide](docs/TECHNICAL_REFERENCE.md) | [Installation](docs/INSTALL.md) | [Tutorial](docs/TUTORIAL.md)

[Release downloads](https://github.com/HoneyBadgerUniverseLLC/Mellivora_OS/releases) | [16.0.1 release notes](docs/release-16/RELEASE-16.0.1.md) | [Known issues](docs/KNOWN_ISSUES.md)

Try Mellivora in a fresh BIOS x86 virtual machine using QEMU. The project
uses a Debian x86/KVM test host. Physical PC boot and installation
remain experimental.

Fresh unencrypted system images and installations use HBFS v4. Existing
plain v3 volumes are preserved. Experimental encrypted volumes are refused;
see [Experiment/Encryption](Experiment/Encryption). No automatic
in-place conversion occurs. Back up disks before installing, and
use only disposable VM disks for experiments.

The source tree provides 210 syscalls, 133 built-in shell commands,
16 reusable `.inc` libraries and 44 source files in the sample collection.

Source history: v1.0 → v16.0.1. Previous published version:
[v16.0.0](https://github.com/HoneyBadgerUniverseLLC/Mellivora_OS/releases/tag/v16.0.0).

Original Mellivora/OS code is [GPL-3.0-only](LICENSE). Earlier MIT grants and third-party licenses remain in effect; see [legacy license](LICENSE-MIT-LEGACY). The independent TesseraGrid code and HB PILOT core retain the terms recorded in [universal app notices](c/prog/universal/NOTICE.md); bundled libsodium retains its [ISC license](c/crypto/libsodium/LICENSE).

Maintained by Honey Badger Universe LLC. Existing copyright, license grants and third-party notices remain in effect.

## Community

Join the [Honey Badger Universe Discord](https://discord.gg/Vu2sq8WYbN) for informal project discussion. Please use GitHub for reproducible bug reports and source changes.

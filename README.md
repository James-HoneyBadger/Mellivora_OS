![Mellivora/OS](hb-classic-banner.svg)

# Mellivora/OS

A hobby operating system for 32-bit x86 PCs, written in assembly and C. It has its own kernel, filesystem, shell, graphical desktop, programming tools and user applications.

Developed primarily under QEMU and tested with UTM. The 15.2.0 candidate includes a Live CD and legacy BIOS Live USB. It has booted on a physical Intel Core 2 PC, but page faults and unexpected resets make physical hardware unsuitable for normal use. Physical installation is not qualified.

Source history: v1.0 → v15.2.0. Latest published release: v15.1.1; the v15.2.0 candidate is awaiting final qualification.

The current tree provides 210 syscalls, 137 built-in shell commands, 18 reusable `.inc` libraries and 46 source files in the sample collection.

[Downloads](https://github.com/HoneyBadgerUniverseLLC/Mellivora_OS/releases) | [Installation](docs/INSTALL.md) | [Tutorial](docs/TUTORIAL.md) | [Technical reference](docs/TECHNICAL_REFERENCE.md)

[GPL-3.0-only](LICENSE). Earlier MIT grants and third-party licenses remain in effect; see [legacy license](LICENSE-MIT-LEGACY).

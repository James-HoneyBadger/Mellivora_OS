# UTM manual acceptance — Mellivora live & install

This is the manual acceptance matrix for a real UTM machine configured like the
one that originally failed: an **ordinary PC IDE topology**, not a QEMU
shortcut. It reproduces the reported failure conditions — CD-ROM on the
**primary** IDE channel, hard disk on the **secondary** IDE channel, and the
**i8042 (PS/2 keyboard) controller disabled** — and requires each step to pass
before the release is claimed. It is a checklist for a human, not an automated
gate; run it against a build produced by `make live`.

## Machine configuration

| Item | Setting |
| --- | --- |
| System | `pc` (i440FX/PIIX chipset), 512 MB RAM, 1 CPU |
| CPU | anything advertising a Pentium 4 or later (`family >= 15`, fxsr+sse+sse2); UTM's default x86-64 CPU is fine |
| CD-ROM | IDE, **primary channel, master** (`ide0`), attached to `mellivora-live.iso` |
| Hard disk | IDE, **secondary channel, master** (`ide2`), blank, at least 128 MB |
| Boot order | CD-ROM first, then hard disk |
| Keyboard | **disabled / no PS/2 device** (this is the condition that used to wedge the boot drain) |
| Display | VGA text mode (or UTM's default) |

The CD-on-primary / disk-on-secondary layout is deliberate: it is the topology
the preserved image-installer failed on, and it is the one the kernel's
boot-device selection must handle without redirecting a write.

## Acceptance matrix

For each step, record PASS or FAIL with the observed serial/VGA output. A
failure stops the run; do not claim a later step based on an earlier failure.

| # | Action | Required observation | Pass criteria |
| --- | --- | --- | --- |
| 1 | Boot the live ISO with no hard disk attached | Boot menu appears: Try / Install / Diagnostics / Boot from Hard Disk | Menu readable; no hang |
| 2 | Choose `1. Try Mellivora OS` | Serial reaches `LIVE_BOOT`, `LIVE: root populated from archive`, then `MELLIVORA_BOOT_OK` | All markers, no `CPU EXCEPTION` |
| 3 | At the live shell: `mkdir /utmt; echo utm-live > /utmt/f.txt; cat /utmt/f.txt` | `utm-live` reads back | File created, written and read in RAM |
| 4 | Run `banner LIVE` | Banner art prints | A native program runs from the RAM root |
| 5 | Run `sysinfo` | System information prints | Hardware/self-test report present |
| 6 | `reboot`, then boot the ISO again and `cat /utmt/f.txt` | `File not found` | RAM root is volatile across restart |
| 7 | Attach the blank disk (secondary master), boot the ISO | `ATA_SLOTS P-A-` (CD primary, disk secondary) | Topology reported, no `ATA_AMBIGUOUS` |
| 8 | Choose `2. Install Mellivora OS` | Installer lists disks with model and capacity; select with Up/Down and Enter | Disk identity shown |
| 9 | Review disk and warning; select Erase and Install with Right, then Enter | `INSTALL_VERIFIED`, then `Installation complete; Shut Down and Restart choices` | Installation verifies before reporting success |
| 10 | Detach the ISO (leave the **empty CD drive** in place), press Enter | Machine restarts | Restart is real, not a hang |
| 11 | Boot from the installed disk, CD drive still empty on primary | `MELLIVORA_BOOT_OK` | Boots without removing or reordering the optical drive |
| 12 | `echo utm-persist > /persist.txt; reboot; cat /persist.txt` | `utm-persist` reads back after reboot | Files persist on the installed disk |
| 13 | Run `banner LIVE` on the installed system | Banner prints | Installed applications run |
| 14 | Leave the machine idle at the shell for 2 minutes | No `CPU EXCEPTION`, no spontaneous fault | Stable idle |

## Notes on the failure modes this matrix targets

- **Step 7** proves the boot device is chosen by identity, not by channel
  order: with the CD on primary and the disk on secondary, the live session
  must still mount its RAM root and leave the disk alone.
- **Steps 9–11** prove the installation completes, restarts, and boots with
  the optical drive still configured on the primary channel — no removing
  virtual hardware or reordering IDE devices.
- **Steps 2, 6, 14** prove the i8042-less machine reaches and holds the shell:
  the kernel's bounded 8042 drain must not spin forever on a stuck controller.

## Independent emulator and physical PC status

QEMU passes the automated equivalents of steps 1–14 (`make check-live`,
`make check-install`). The keyboard condition that originally failed — i8042
disabled with a USB keyboard attached — is now covered by a QEMU run with
`-machine pc,i8042=off`, an EHCI controller and a USB keyboard: the boot menu
is selected, `install` is typed, the wizard is driven with Up/Down/Enter, the
install verifies (`INSTALL_VERIFIED`) and the installed disk boots. This
exercises the exact path that wedged the wizard in UTM. UTM and physical PC
results are still **NOT TESTED** until a human completes this matrix; record
them here and keep the "development candidate" status until the matrix is
green and the maintainer has approved.

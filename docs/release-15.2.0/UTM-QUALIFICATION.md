# UTM qualification environment for Mellivora 15.2.0

This is the disposable UTM machine the manual acceptance matrix in
[live-install-utm-acceptance.md](../live-install-utm-acceptance.md) must be run
on, and the record of what was and was not observed. **Nothing in this file is
a test result.** Every row below is `NOT TESTED` until a human runs it and
writes down what the machine did.

## Status on this host

- UTM is installed (`/Applications/UTM.app`, `utmctl` in `/usr/local/bin`).
- No virtual machine was created, booted or modified during this qualification.
  Creating a UTM machine is a GUI action in the maintainer's session, and this
  work ran unattended; starting one would also have meant booting a guest on
  the same host as the automated matrix and risking a false attribution.
- The automated equivalents of every step pass in QEMU, including the
  i8042-less USB-keyboard path. That is evidence about QEMU, not about UTM.

## The machine to create

Create a **new** machine (UTM → Create a New Virtual Machine → Virtualize →
Other). Do not reuse an existing one, and do not attach a disk that holds
anything.

| Setting | Value |
| --- | --- |
| Architecture | x86_64, emulated (not Rosetta, not virtualised) |
| System | `pc` (i440FX/PIIX) |
| Memory | 512 MB |
| CPUs | 1 |
| CD/DVD | IDE, primary channel, master (`ide0`) |
| Hard disk | IDE, secondary channel, master (`ide2`), blank, 128 MB or more |
| Boot order | CD/DVD first, then hard disk |
| Keyboard | no PS/2 device (`i8042` disabled) |
| Display | UTM's default (VGA text is enough) |

The two conditions that matter are the ones the original failure had: the disc
on the **primary** channel with the disk on the **secondary** channel, and no
i8042 keyboard.

## Disc to attach

Build the disc from the exact release candidate, not from a working tree:

```bash
# In a fresh checkout of the candidate commit
python3 tools/live_iso.py publish --clean
python3 tools/live_iso.py verify-published
shasum -a 256 mellivora-live.iso
```

Attach that `mellivora-live.iso`. Record its SHA-256 in the table below so the
result is tied to bytes rather than to a filename.

## Results

Fill in the observation for each step; the required observation is in
[live-install-utm-acceptance.md](../live-install-utm-acceptance.md). A failure
stops the run.

| # | Step | Observation | Result |
| --- | --- | --- | --- |
| 1 | Boot the disc with no hard disk | Boot menu, no hang | NOT TESTED |
| 2 | Choose Try | `LIVE_BOOT`, `LIVE: root populated`, `MELLIVORA_BOOT_OK` | NOT TESTED |
| 3 | Create, write and read a file in the live session | Content reads back | NOT TESTED |
| 4 | Run a native program (`banner LIVE`) | Banner prints | NOT TESTED |
| 5 | `sysinfo` | Hardware report prints | NOT TESTED |
| 6 | Reboot and look for the file | Not found (RAM root is volatile) | NOT TESTED |
| 7 | Attach the blank disk on secondary, boot | `ATA_SLOTS P-A-`, no `ATA_AMBIGUOUS` | NOT TESTED |
| 8 | Run `install` | Target list shows the disk | NOT TESTED |
| 9 | Select the disk, confirm Erase and Install, type the model | Install verifies (`INSTALL_VERIFIED`) | NOT TESTED |
| 10 | Detach the ISO, keep the empty CD drive, press Enter | Machine restarts | NOT TESTED |
| 11 | Boot the installed disk with the empty CD drive in place | `MELLIVORA_BOOT_OK` | NOT TESTED |
| 12 | Write a file, reboot, read it | Content persists | NOT TESTED |
| 13 | Run a program on the installed system | Runs | NOT TESTED |
| 14 | Idle at the shell for two minutes | No `CPU EXCEPTION`, no fault | NOT TESTED |

Also record, for the run as a whole:

| Item | Value |
| --- | --- |
| Disc SHA-256 | NOT RECORDED |
| UTM version | NOT RECORDED |
| Host macOS version | NOT RECORDED |
| Date | NOT RECORDED |
| Operator | NOT RECORDED |

## What "pass" has to mean

- The observation is what the screen or serial console actually showed, quoted
  where it matters.
- A step that was not reached is not a pass.
- Any `CPU EXCEPTION`, any write to a disk that was not selected, or a machine
  that needs the optical device removed to boot is a failure of the candidate,
  not of the checklist.

## After the run

1. Delete the UTM machine and its disks; the disc is the only artifact worth
   keeping.
2. Copy the completed table into
   [QUALIFICATION.md](QUALIFICATION.md) with the disc hash.
3. Only then can the release recommendation be reconsidered; the automated
   matrix does not substitute for this one.

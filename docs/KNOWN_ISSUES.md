# Known issues — Mellivora 15.2.0

This is the open-issue list for the 15.2.0 candidate. It is deliberately short:
anything that is fixed has its own entry in [CHANGELOG](../CHANGELOG.md) and the
qualification ledger ([docs/release-15.2.0/QUALIFICATION.md](release-15.2.0/QUALIFICATION.md)).

Severity is about the effect on a user of the release, not about how hard the
fix is. `HIGH` items must be closed before publication; `MEDIUM` and `LOW` may
ship if they are documented here.

## Open

### EXPERIMENTAL — physical PC support

The Dell Core 2 test machine booted the DX4 Live USB, populated its RAM root,
and accepted shell commands. An ACPI table scan page fault and a reset on
launching Tetris were observed. Bare-metal use is a technology preview;
physical installation is not qualified. Use Try only, preferably with internal
storage disconnected. The USB image requires legacy BIOS/EDD, not UEFI.

### MEDIUM — intermittent live root setup failure

An earlier warm optical reboot and Dell trials failed archive validation.
DX4 adds BIOS read retry/length checks and explicit memory reservation; the
Dell reached its shell, and all DX4 USB live gates passed. Root cause is not
conclusively established; failures halt before the normal shell or installer.

### MEDIUM — USB controller coverage

UTM installation and independent disk boot succeeded after the basic UHCI hub
keyboard repair. One active USB device, single-level full-speed hubs only;
multiple controllers, nested hubs and xHCI are not comprehensively supported.

### MEDIUM — optical boot order after installation

Installation and disk-only boot succeeded in interactive QEMU testing. Eject
the ISO before restarting, or select option 4 on the optical boot menu.

### LOW — keyboard repeat and experimental desktop

Keyboard repeat is functional but slow in the PS/2 control. Burrows is
experimental and is not a release acceptance gate.

### HIGH — GitHub CI has not run on the candidate commit

The local `make check-strict` is not CI. The run that failed on PR #8
(`FAULT_FAIL write after clear failed`) was on code that predates the HBFS
fixes in this tree; the fault case is now covered locally five times in a row,
twice in one boot, and after crash recovery, but a green CI run on the
candidate commit is still required.

### MEDIUM — a directory whose own block is marked free is not repaired

If the allocation bitmap loses a *directory's* block, `repair`'s walk cannot
trust the directory and reports `bad` entries plus the blocks it could not
reach, then refuses to fix. Refusing is safe — the volume is left exactly as
it was — but the leak count in that report is larger than the real leak count,
and nothing repairs the directory's own allocation automatically. Use
`fsck_hbfs.py` offline for that case.

### MEDIUM — a persistent I/O failure leaves the volume read-only until reboot

When a write fails, the transaction is rolled back (or the commit is not
reported); if the rollback itself cannot be written, the volume is latched
read-only until it is mounted again and the journal is replayed. This is the
intended contract, but it means a transient adapter error can require a reboot
before writes resume.

### LOW — `make live` refuses to overwrite a published disc

`mellivora-live.iso` with a manifest beside it cannot be replaced by
`make live`; use `make live-publish`, or `LIVE_ALLOW_OVERWRITE=1` for a
scratch build. This is a safety rule, not a defect, but it changes the
development workflow.

### LOW — physical PC support is experimental

Mellivora is developed and qualified under QEMU. Real hardware boots are
supported on a best-effort basis; the live disc and installer are qualified on
BIOS-compatible virtual machines only.

## Closed in this release

- HBFS write failures were reported as success (commit carry flag ignored).
- v3 images were written with version field 1, so they ran without a journal.
- `repair` under-reported duplicate block ownership and could call a volume
  with two owners "fixed".
- `repair` treated a v4 extent file's runs as leaks, which would have freed
  live data on a v4 volume.
- The live ISO gates rebuilt the published disc, leaving its checksum and
  manifest describing bytes that no longer existed.
- `check-repair`'s fixture freed a block the guest's own boot could claim,
  which turned one rare failure into a flaky one.

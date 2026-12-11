# Known issues — Mellivora 15.2.0

This is the open-issue list for the 15.2.0 candidate. It is deliberately short:
anything that is fixed has its own entry in [CHANGELOG](../CHANGELOG.md) and the
qualification ledger ([docs/release-15.2.0/QUALIFICATION.md](release-15.2.0/QUALIFICATION.md)).

Severity is about the effect on a user of the release, not about how hard the
fix is. `HIGH` items must be closed before publication; `MEDIUM` and `LOW` may
ship if they are documented here.

## Open

### HIGH — the UTM manual matrix has not been run

The live disc and the native installer pass every automated equivalent in QEMU,
including the i8042-less USB-keyboard path, but no human has run the matrix on
a real UTM machine. [live-install-utm-acceptance.md](live-install-utm-acceptance.md)
and [release-15.2.0/UTM-QUALIFICATION.md](release-15.2.0/UTM-QUALIFICATION.md)
are the checklists; every row is NOT TESTED.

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

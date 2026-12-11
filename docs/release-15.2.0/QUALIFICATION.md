# 15.2.0 qualification ledger

Status: HOLD. Setup only; no integrated build has passed.

| Phase | Status | Evidence |
| --- | --- | --- |
| 01 source integration | Complete | Merge `8e5ebbc`; five conflicts resolved; host suites and guest boot clean |
| 02 filesystem | In progress | Root cause reproduced on 4a222bf; commit-failure propagation repaired; sett/durability/v4 gates pass |
| 03 strict regression | Pending | Not started |
| 04 installer | Pending | Older ISO passes four automated gates; independent UTM pending |
| 05 release | Pending | No tag, publication or final artifact |

Append dated entries with source commit, exact command, exit status, actual results, artifact/log paths, and blockers. Do not replace historical failures with a green summary.

## Phase 01 — source integration (2026-12-10)

- Candidate commit `8e5ebbc`, branch `release/qualification-15.2.0`, merge of
  `review/live-iso-source` (`6a859b4`) with `--no-ff`.
- Ancestry verified before the merge: `git merge-base HEAD review/live-iso-source`
  = `48e96df`; `8b0e07d` (LLC main) and `4a222bf` (PR #8) are both ancestors.
- Conflicts were five, not four: `kernel/ata.inc`, `Makefile`,
  `.github/workflows/release-iso.yml`, `README.md` and `.vscode/tasks.json`.
  - `kernel/ata.inc`: kept the multi-device driver and reworked PR #8's
    completion wait (`ata_wait_complete`) to take the selected device's
    task/control ports; it still settles with four alternate-status reads,
    rejects BSY/ERR/DF and a lingering DRQ, bounds the poll, and runs before and
    after FLUSH CACHE.
  - `Makefile`: union of both gate lists (nothing relaxed).
  - `release-iso.yml`: exact tag checkout plus commit assertion, TAG via the
    environment, no bit-reproducibility claim; dropped the duplicate `ref:` key
    the incoming side carried, which would have made the workflow invalid.
  - `README.md`: kept the concise version; the alternate README advertised
    unqualified v4 features and linked the legacy personal repository.
  - `.vscode/tasks.json`: union of both task sets.
- Follow-ups the merged tree required: built-in count is 137 (README,
  `docs/spec/SHELL.md`, `docs/ROADMAP.md` corrected — `check-doc-claims` had
  started failing), and `.gitignore` kept one `.DS_Store` entry instead of two.
- `git diff --check` clean; no conflict markers in `kernel/ install/ tools/
  tests/ docs/ .github/ .vscode/ c/ programs/ browser/ Makefile README.md`.
- `make full` (clean `image-rebuild`) exit 0. Host suites: format-selection 3/3,
  journal 11/11, checksum 29/29, extents 15/15, `test_hbfs.py` 2744/2744 — all
  exit 0. `make check-docs` 92 documents PASS; `test_doc_claims.py` 9/9.
- Guest: fresh `mellivora.img`, strict fsck clean; boot + `dhcp` PASS
  (`DHCP configured: 10.0.2.15`); `ls /bin` 249 files; strict fsck after the
  session clean. `python3 tests/test_hbfs_v4_recovery.py` PASS.
  `python3 tests/test_multidev.py mellivora.img` 21/21 PASS (secondary master
  writes, ATAPI-primary disk-secondary, sentinel byte-identical, ambiguity
  refused).

## Phase 02 — filesystem integrity and durability (2026-12-10)

### Root cause reproduced on the pre-merge tree

- Control checkout: local clone of this repository at `4a222bf`, branch
  `development/hbfs-v4-15.2.0`. Its `populate.py` writes v3 images with version
  field 1 (`struct.pack_into('<I', sb, 4, 1 if version == 3 else 4)`); the kernel
  enables the journal for version >= 2, so every v3 image built there mounts as
  v1 and runs with no crash recovery.
- Commands: `make full`, then
  `python3 tools/qemu_drive.py <copy> "dhcp" --then "fault_inject_test"
  --expect FAULT_OK`, then `python3 tools/fsck_hbfs.py <copy> --strict`.
- Result (exit 0 for the guest, exit 1 for fsck):
  `WARN block 2724 is marked allocated but unreferenced`,
  `WARN superblock free count is 520453, bitmap implies 520452`,
  `PASS 2 warning(s) (strict: FAIL)`. This is the marker class the public Sett
  crash gate reported (`block 197 (/sett.bin) referenced but unallocated`,
  free-count mismatch): a v3 volume running without its journal leaves the
  resident bitmap holding a phantom allocation after a failed write.
- The same sequence on the merged candidate leaves strict fsck clean (three
  consecutive runs).

### Defects found in the merged source and repaired

1. Every caller of `hbfs_journal_commit` except `hbfs_sync` and `hbfs_set_label`
   ignored its CF. A commit that could not be made durable rolls the
   transaction back (or latches the volume read-only), so reporting success
   told the caller a file, directory or metadata change existed when the volume
   did not have it. Allocation was the worst case: a block handed out after a
   failed commit is written, then referenced by a later entry, producing
   exactly "referenced but unallocated". All 13 call sites now propagate CF.
2. `hbfs_create` ignored `hbfs_save_root_dir`'s CF, and so did `sys_chmod`,
   `sys_chown`, `sys_symlink` (rename), `sys_unlink` on directories,
   `sys_truncate` and `settime`. `hbfs_mkdir` ignored both the directory write
   and the commit.
3. `sys_rmdir` freed the directory's blocks without checking the free, which
   rolled back on failure.
4. `sys_defrag` committed a transaction whose superblock write had just failed;
   it now aborts, restoring the logged pre-image instead of declaring the pass
   durable.

### Deterministic regression for the commit boundary

- New fixture `programs/fi_disk_sweep.asm` (`fi_disk_sweep <skip>`) and new
  fault mode `FI_OP_IO_AT` (SYS_FAULTINJECT op 6: let ECX writes pass, fail the
  next EDX). A budget cannot reach the commit marker - the journal marks the
  transaction failed on the first write it cannot log - so the position is
  walked instead, one boot per position.
- New gate `make check-disk-fault` (`tests/test_hbfs_disk_fault.py`): control
  create, positions 0..25, then one boot that lets the journal settle and a
  strict fsck.
- Merged candidate: `positions: 0:E .. 12:E 13:O 14:E 15:O .. 25:O`, every
  position reports the error or reads back, strict fsck clean.
- Same fixture on the control checkout (`4a222bf` journal code, only the
  `FI_OP_IO_AT` facility backported, image version field patched to 3 so the
  journal is active): position 9 succeeds but leaves
  `WARN superblock free count ... bitmap implies ...`; positions 10 and 11 print
  `FI_SWEEP_FAIL D` (the create returned success for a rolled-back file) and
  leave `ERROR /: entry 51 has an empty name`. The gate fails without the fix.

### Gates run on the candidate

- `make check-sett-crash` → PASS, 18 crash points (transaction replayed old 7 /
  new 10; one write old 5 / new 4; none mixed).
- `make check-durability` → PASS, 8 power-cut iterations across five workloads.
- `python3 tests/test_hbfs_v4_recovery.py` → PASS (fresh v4 strict fsck,
  boot-only control, fault/recovery cycles each followed by strict fsck).
- `python3 tests/test_multidev.py` → 21/21.
- `python3 tests/test_hbfs_format_selection.py` 3/3, `test_hbfs_journal.py`
  11/11, `test_hbfs_checksum.py` 29/29, `test_hbfs_extents.py` 15/15.
- `fault_inject_test` three consecutive times on one image, each followed by
  strict fsck: PASS / clean every time.
- `make lint` PASS.

### Residual risks (phase 02)

- A commit marker can be durable while the following clean-superblock write
  fails; the volume is then latched read-only until the next mount replays a
  log that already holds its commit (a no-op). This is safe but shows up as a
  dirty-journal warning in offline strict fsck until the machine reboots. The
  disk-fault gate boots once for that reason.
- `make check-journal-crash` (10 000 iterations) is still to run; see phase 03.

## Phase 03 — integrated regression (2026-12-10, first pass)

- Source commit `74643c0`; `make image-rebuild` (clean populate, strict fsck
  clean), then `make check-strict` (`make -j1 check CHECK_ALLOW_SKIP=0`).
- Gates that passed in that run: build, parity, C module, samples, boot,
  check-runtime (serial, syscalls, fork/exec, VFS, signals, COW, x87/SSE, C
  module, desktop, heap, mmap, PE loader...), check-twovm, check-loader,
  check-crypt, capacity, check-perf (`guest latency and footprint within
  baseline (p4)`), check-heap, check-desktop, check-bhive, check-usb, streams,
  compress, volume, acl, snapshot, check-durability (8 power-cut iterations),
  check-disk-fault (`positions: 0:E .. 12:E 13:O 14:E 15:O .. 25:O`, strict
  fsck clean), check-sett-crash (18 points, none mixed).
- `make check-journal-crash` (10 000 random crash/replay iterations): PASS,
  11/11 host journal checks, "10000 random crash/replay iterations leave a
  consistent volume".
- **Observed failure, not yet explained:** `check-repair`, step "the repair
  survives a reboot", reported `repair entries 397 blocks 2728 leaks 0 shared 0
  bad 0 lost 1` and `REPAIR_ISSUES` where `REPAIR_CLEAN ... lost 0` was
  required. The same gate then passed five consecutive isolated runs
  (`make check-repair` x5) and passed again in a three-gate sequence
  (`check-disk-fault`, `check-sett-crash`, `check-repair`). The gate is NOT
  recorded as passing in the strict run; the strict suite has to be repeated on
  the final tree and this line removed only when it passes there.
- Remaining gates after the failing one were run separately and passed:
  check-smp, fsck, check-hbfs-checksum, check-hbfs-extents, check-hbfs-journal,
  check-hbpkg, check-multidev (21/21), check-live-iso (lifecycle rules),
  check-live, check-install, check-ehci-kbd.

## Phase 04 — installer and Live ISO (2026-12-10)

- `python3 tools/live_iso.py publish --clean` exit 0. Candidate
  `mellivora-live.iso`, sha256
  `dc77ed7fc8656554294b71ed3fc54ccaa4b1a791fd13870156f5a0a94d7bd204`, 16 336 896
  bytes, manifest `mellivora-live.manifest.json`, generation
  `.build/live-iso/generations/20261211T065137Z-5407ec591bf2`.
  Gates run against those exact bytes: live, install, ehci, capacity.
- `make check-live check-install check-ehci-kbd` against the published disc:
  live boot with no hard disk, RAM root volatile across reboot, sentinel disk
  byte-identical, 128 MiB install boots, boot-menu Install auto-run, PS/2
  slot-0 wizard, optical chainload and failed-chainload recovery, files persist
  across reboot, boots with an empty CD drive, cancel at selection, cancel at
  confirmation, undersized disk refused, simulated write failure, second disk
  untouched, EHCI keyboard on an i8042-less machine - all PASS.
- Capacity matrix inside the publish gate: 17 MiB refused with the disk
  untouched, 18 MiB, 23 MiB, 64/128/256/512/768 MiB, 1 GiB and 2 GiB install,
  2050 MiB refused above the ceiling - all PASS.
- Not tested: the UTM human matrix in docs/live-install-utm-acceptance.md.
  It is a checklist for a human on a real UTM machine; nothing in this run
  observed it, so every row stays NOT TESTED.

# 15.2.0 qualification ledger

Status: maintainer approved scope for 15.2.0 on 2026-12-11; final CI and publication pending. Earlier evidence below is historical. Bare-metal support is an experimental preview, not a qualified installation target.

| Phase | Status | Evidence |
| --- | --- | --- |
| 01 source integration | Complete | Merge `8e5ebbc`; five conflicts resolved; host suites and guest boot clean |
| 02 filesystem | Complete | Root cause reproduced on 4a222bf; commit-failure propagation repaired; new disk-fault gate; sett/durability/v4 gates pass |
| 03 strict regression | Complete (local) | `make check-strict` exit 0 on `8bda852`, no skips; GitHub CI not run |
| 04 installer | Complete (automated) | Live/install/EHCI/capacity gates on the published bytes; UTM human matrix NOT TESTED |
| 05 release | HOLD | Local artifacts built and verified on `8bda852`; no tag, upload or publication |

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

## Phase 03 — integrated regression, final run (2026-12-11)

- Final tree `8bda852`, clean `make image-rebuild` (395 entries, strict fsck
  clean), then `make check-strict` = `make -j1 check CHECK_ALLOW_SKIP=0`.
- **Exit 0**, 3409 PASS lines, 0 FAIL, 0 SKIP. Every gate `make check` names ran:
  build, parity, C module, samples, boot, runtime (serial, syscalls, fork/exec,
  VFS, signals, COW, x87/SSE, C module, desktop, heap, mmap, PE loader),
  two-VM, loader, crypt, capacity, guest latency against the p4 baseline, heap,
  desktop, BHive, USB, streams, compress, volume, ACL, snapshot, durability
  (8 power-cut iterations), disk-fault (positions 0..12 E, 13 O, 14 E, 15..25 O,
  strict fsck clean), Sett crash (18 points, none mixed), repair, SMP soak,
  fsck, HBFS checksum/extents/journal, hbpkg, multi-device (21/21), live ISO
  lifecycle rules, live boot, install, EHCI keyboard.
- Caveat on those live gates: `check-live`, `check-install` and `check-ehci-kbd`
  boot the disc at the published path, and at the time of that run the disc had
  been published from `74643c0` (before the version bump). The working tree's
  `mellivora-live.iso` was then replaced with the candidate built from
  `8bda852` (sha256 `38e3dbbc...d38267`), and
  `make check-live check-install check-ehci-kbd` was re-run on it: exit 0,
  14 PASS, `live boot: all checks passed`, `install: all checks passed`,
  `EHCI keyboard gate: i8042-less USB keyboard reached the shell`.
- `make check-journal-crash` (10 000 iterations) PASS on the same source.
- Two strict runs before this one failed at `check-repair`; the cause and the
  fix are recorded below. The failures are not removed from this record.

### check-repair: what failed and why (recorded, fixed)

- First strict run (`74643c0`): `the repair survives a reboot` failed with
  `repair entries 397 blocks 2728 leaks 0 shared 0 bad 0 lost 1` /
  `REPAIR_ISSUES` where `REPAIR_CLEAN ... lost 0` was required. Five isolated
  runs and a three-gate sequence passed on the same source.
- Second strict run (`cc234dd`): identical failure, identical counts.
- Reproduced deterministically on the image state the failing run left behind.
  The fixture freed block 500 (a live file's block) in the bitmap and then ran
  `repair fix`. The guest writes its own state during that boot and allocation
  takes the lowest free block, which was then 500: `/bin/basic` and `/sett.bak`
  ended up sharing it. `repair` then reported `shared 1` in `repair fix` (its
  arithmetic cannot see a duplicate when the bitmap also had that block marked
  free) and rebuilt the bitmap, leaving a doubly-owned block that offline fsck
  rejects; the second check saw the second claim as `lost 1`.
- Fix (`8bda852`): the fixture frees the *last* block the volume has allocated
  instead of a fixed early one, so a boot-time write cannot reach it before
  `repair` looks. Assertions are unchanged. Verified on the failing image state
  and three more times.
- Residual product gap, not fixed: `repair`'s `shared` count is computed as
  `claims - (allocated - leaks + missing)`, which under-reports two entries
  naming a block that the bitmap also had marked free. The tool reported
  `shared 1`, then `REPAIR_FIXED`, on a volume offline fsck reports as
  `block 500 owned by both '/bin/basic' and '/sett.bak'`. Nothing in the suite
  depends on this any more, but a doubly-owned volume should not be called
  fixed.

## Phase 05 — release package (2026-12-11, HOLD)

### Decision: v4 is not the new-install default

- The kernel formatter writes a v3 volume (`HBFS_VERSION_V3`), and a v4 volume
  is formatted by `populate.py --version 4` and mounted read-write only when
  its feature word sets the journal bit. Making v4 the default for new installs
  is a format change to the formatter, not a qualification step, and the
  maintainer plan forbids new features in this work package.
- v4 is qualified for explicit use: mount, refusal, 8/8 checksum regions,
  fragmented and inline files, extent create/truncate/delete, descriptor I/O,
  program loader over a run list, writer, reformat, read-only refusal,
  corrupted-superblock refusal (`tests/test_v4_mount.py`) and guest
  fault/recovery cycles (`tests/test_hbfs_v4_recovery.py`) all pass.
- v3 features on a corrected version-3 image pass: streams, ACL, compress,
  snapshot, volume, repair, crypt.
- No automatic upgrade of an existing volume; `populate.py` refuses a
  cross-format request without writing.

### Local release candidate

Built in a fresh clone of commit `8bda852` (`git clone --no-hardlinks`,
`git checkout 8bda852`, `make full`, strict fsck clean, `validate-version`
PASS), not in the working tree, so no stale build product could be packaged.

| Artifact | Size (bytes) | SHA-256 |
| --- | --- | --- |
| `mellivora.iso` | 269 768 704 | `458d36701aeda9a195a6122e047d859e1f192a5a9c5cf5daea7829538517c0a7` |
| `mellivora-lite.iso` | 68 442 112 | `0997aad67451c3d7b2efa7e499d41fa9f00216b5feca8d802b8b41d03acac181` |
| `mellivora-live.iso` | 16 338 944 | `38e3dbbc272b14ced4efc5cc8cd8bfe5653b9576b260b59ab1a6850cd8d38267` |
| `mellivora.iso.gz` | 1 403 747 | `114702621abf00ba1b65bd54f3798699e892feee942d540e169f4f7b0505a8b7` |
| `mellivora-lite.iso.gz` | 1 207 362 | `4ab8da6bb295051629e4200e4472ce090435ce0ecda652666be80f624c2dcd62` |
| `mellivora-live.iso.gz` | 1 224 502 | `3499fc66a55163a54e13261be6b5b8fc32ae7a01debe8bf9840ec6d1e74df2a0` |

- The candidate is kept at `.build/release-15.2.0/` in this workspace
  (`mellivora.iso`, `mellivora-lite.iso`, `mellivora-live.iso`, the three
  `.gz`, `SHA256SUMS`, the live manifest and checksum, `rc-toolchain-report.txt`);
  `shasum -a 256 -c SHA256SUMS` passes there. The published path in the
  working tree holds the same live disc, whose manifest names `8bda852`.
  `.build/` is ignored, so none of this is committed.
- `SHA256SUMS` covers all six; `mellivora-live.iso.sha256` and
  `mellivora-live.manifest.json` were written by the publisher. The manifest
  records `source.commit = 8bda852aa1f15c89ee4cd8e246d2f43add9cc32d`,
  `dirty: false`, 910 files hashed, fingerprint
  `410e22e81d2f5775cc9b14c888bdd97ed15b3b51c395ab646e83e1b6d5edb9e4`, and the
  toolchain (NASM 2.16.03, xorriso 1.5.6.pl02, Python 3.13.6, GNU Make 3.81,
  i686-elf-gcc 16.1.0, QEMU 10.0.3).
- Every gzip decompresses to the ISO it names: `gunzip -c | sha256sum` matches
  the table above for all three.
- `tests/test_iso.py` (structure), `tests/test_installer_cancel.py` (cancel,
  disk selection, untouched sectors), `tests/test_installer_verify.py`
  (mis-addressed write refused) and `tests/test_iso.py --end-to-end` (install
  onto a blank disk, boot the installed disk) pass on the candidate
  `mellivora.iso` (39 PASS). The lite disc passes the structure gate.
- `tools/live_iso.py validate --iso mellivora-live.iso` on those exact bytes:
  live exit 0 in 97.3 s, install exit 0 in 624.5 s, EHCI exit 0 in 40.7 s,
  capacity exit 0 in 779.7 s.
- `tests/test_install.py --iso mellivora-live.iso --keep` installs from the
  packaged live disc and boots the installed disk; the target it produced
  passes `tools/fsck_hbfs.py --strict` afterwards
  (`345 entries, 3383 referenced, 3387 allocated, PASS`).

### Outstanding before publication

- GitHub CI has not run on this branch. The local strict pass is not CI.
- The UTM human matrix in `docs/live-install-utm-acceptance.md` is NOT TESTED:
  no human run on UTM was observed in this work.
- The public 15.1.1 release is untouched; nothing was tagged, pushed or
  uploaded.
- Recommendation: **HOLD** until CI is green on this commit and the UTM matrix
  is completed by the maintainer.

## December 11 — interactive QA and release scope

Maintainer approved 15.2.0 for release as a VM-focused operating system. UTM
interactive USB keyboard, installer navigation, native installation and disk-only
boot confirmed by operator after the hub repair; not every UTM matrix row was
repeated. Earlier PS/2 QEMU disk persistence and filesystem operations passed.
DX4 Live USB passed boot, volatility and sentinel integrity; exact local logs
`bare-metal-dx4-qa.log`. Dell boot, RAM root and shell/ls confirmed; ACPI DSDT
page fault and Tetris-triggered reset observed. Physical install unqualified.
Cold-boot persistence and full strict CI on final commit are not yet recorded.
No tag or public release until final gates are reviewed.

## December 11 — remote console regression

CI on 2ef0455 passed the ISO and live installer jobs but failed two-machine
networking step 24, remote `dir /docs`. The shell cursor-editing repair changed
`.execute` to consume `line_len`; `console_take` still supplied only ECX and
EDI, leaving `line_len` zero at the empty prompt. The candidate fix initializes
`line_len` when taking the authenticated queued command. The existing two-node
suite exercises one-shot and interactive remote commands. Fresh local control
and patched images are being tested independently; final results are not yet
recorded. No test bypass or timeout relaxation.

## December 12 — Dell qualification and recovery hardening

Release scope: Dell x86 VM qualification replaces the UTM-specific gate.
Burrows remains opt-in and experimental; its production-ready 1.0 target
is Mellivora 16.0. Bare-metal support remains experimental.

Candidate 57a00505e75fc5fe14b965fc236f3daefd345e29: all three GitHub CI
jobs passed. Dell live ISO SHA-256:
9b85be1b984496866a1e41576cf873e72a7c85c977b04a6eaaf9f017defda436.
Maintainer confirmed interactive cold-boot file persistence in KVM.
TCG 768 MiB install, disk-only boot, native program and strict fsck passed.
Two KVM 768 MiB installs timed out during archive population while a large
VM migration was writing to the same mechanical disk. A 128 MiB KVM
installation completed, but the native-program check failed; offline strict
fsck passed. No root cause established. Retest under normal load started after
migration verification. Earlier failures are retained.

PR 8 reconciliation: preserve the existing durable dirty-marker check and
direct reverse undo. Incorporate the clean-journal guard and zero-record
clean-superblock handling; do not import the older commit-marker-on-abort
implementation. On an uncertain commit write or failed rollback cleanup,
leave recovery state intact and refuse writes until remount. Installer now
requires successful sync and a writable filesystem before marking bootable.
Release workflow defers untracked packaging outputs until clean live
publication, and verifies checksums before upload. Publication refuses
missing ISO sidecars and incomplete capacity qualification. Lifecycle
regressions passed locally, and the repaired full image built successfully.
Fault-injection and renewed package qualification are still required.
No release or tag yet; previous qualification does not certify these changes.

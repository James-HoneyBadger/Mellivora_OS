# HBFS v4 qualification evidence

Target: Mellivora/OS 15.2.0. Base: 4a222bf (PR #8).

Baseline recorded December 10, 2026: v3 guest fault injection passed locally and manually, but post-test fsck showed leaked blocks and a free-count mismatch. Fresh v4 strict fsck passed; ordinary v4 boot succeeded; post-boot strict fsck failed because a commit record declared 0 records and held 3. Format selection tests 3/3, host checksum tests 29/29 and host extent tests 15/15 passed. No complete v4 recovery run or release qualification yet.

Update each phase with date, commit, command, exit status, actual results, artifacts, residual risks and next dependencies. A blocked or skipped gate is not a pass.

---

## Phase 01 — baseline and format safety (2026-12-10)

- HEAD: 4a222bf024e9616a71b7fa97f81341c09b1b7cab, branch development/hbfs-v4-15.2.0.
- Tools: Python 3.13.6, NASM 2.16.03, QEMU (qemu-system-x86_64) at /opt/homebrew/bin, Apple clang 21.0.0. Disk free ~82 GiB.
- `make full` → exit 0. `python3 tests/test_hbfs_format_selection.py` → 3/3, exit 0.
- Host suites: `test_hbfs_journal.py` 11/11, `test_hbfs_checksum.py` 29/29, `test_hbfs_extents.py` 15/15, `test_hbfs.py` 2725/2725 — all exit 0.
- FSImage constructor/CLI now preserve an existing format by default and refuse an explicit cross-format request or a nonblank unknown superblock without writing (byte-identical on refusal). Regression tests in tests/test_hbfs_format_selection.py.
- Fresh v4 strict fsck clean; boot-only control clean; repeated fault/recovery cycles clean (see phase 02/03).
- Residual: none for this phase.

## Phase 02 — journal protocol and crash recovery (2026-12-10)

- Root cause A (v4 commit layout): the kernel wrote a 16-byte header CRC at offset 16, while the v4 reference/checker require record count at offset 20 and a whole-sector CRC at offset 24. Fixed in kernel/hbfs.inc `hbfs_journal_commit`; offsets added as constants in kernel.asm.
- Root cause B (replay before discovery): the kernel recovery loop restored pre-images before reaching the commit marker, so a committed transaction could be undone. Rewrote `hbfs_journal_recover` as two-pass validate/classify then replay (scan-before-undo), matching tools/hbfs_journal.py. Committed transactions now survive replay; torn pre-images/commits stop recovery (fail closed).
- `hbfs_journal_abort` now undoes directly from the journal (no commit-marker masquerade) and `hbfs_journal_begin` propagates a failed dirty-marker write (no metadata mutation before a durable marker).
- Verification: `python3 tests/test_hbfs_v4_recovery.py` → exit 0 (fresh v4 strict fsck, boot-only control, 3 fault/recovery cycles each followed by strict fsck). `python3 tests/test_hbfs_journal.py` → 11/11.
- Residual: none for this phase.

## Phase 03 — allocation, cache and fault recovery (2026-12-10)

- Reproduced the v3 leak: `python3 tests/...` (v3 fault test + strict fsck) showed "block 2724/2726 marked allocated but unreferenced" and "superblock free count is 61701, bitmap implies 61700" after `fault_inject_test`.
- Root cause: v3 images built by populate.py carried version field 1; the kernel enables the journal only for version >= 2, so every v3 image mounted as v1 (no journal). A failed transaction left the resident bitmap cache holding a phantom allocation, which leaked to disk on the next successful write.
- Fix: populate.py now writes version 3 for v3 images (matching the kernel's own hbfs_format); kernel `hbfs_journal_abort` invalidates the bitmap/directory caches even on a non-journaled (v1) volume so a phantom allocation can never leak. tests/test_hbfs_checksum.py updated for the corrected v3 version field.
- Verification: v3 fault test (fresh 256 MiB image, dhcp + fault_inject_test, then `tools/fsck_hbfs.py --strict`) → exit 0, "2722 referenced, 2726 allocated, PASS filesystem is consistent". v4 recovery gate re-run → exit 0. `make image-rebuild` rebuilt mellivora.img with version 3; strict fsck clean.
- Residual: none for this phase.

## Phase 04 — complete v4 functional qualification

- Harness fix: tests/test_v4_mount.py `region_digest` read the bitmap and root directory as sectors instead of block-sized regions (16 and 32 sectors instead of 128 and 256), so a read-only-mount write past the first sectors of either region went undetected. It now digests the full bitmap (16 blocks) and root directory (32 blocks).
- Documentation audit: removed stale "v4 mounts read-only" comments in kernel/hbfs.inc and kernel/data.inc; v4 is writable when it declares the journal feature and read-only otherwise.
- v4 matrix (tests/test_v4_mount.py, exit 0): mount/refusal, 8/8 checksum regions, fragmented and inline files, extent create/truncate/delete, descriptor I/O (fd_frag_test, fragload), program loader over a run list, v4 writer create/dir/read, reformat to a clean writable v4 volume, read-only refusal byte-identical, corrupted superblock/root refused byte-identical.
- v3 feature matrix on the corrected version=3 image (all exit 0): `make check-streams`, `check-acl`, `check-compress`, `check-snapshot`, `check-volume`, `check-repair`, `check-crypt`.
- Encryption compatibility: volume encryption remains v3 (AES-256-XTS) and is tested separately; no v4 encryption claim is made or switched.
- Residual: none for this phase.

## Phase 05 — durability and full regression

Pending. Depends on phase 04 (clean).

## Phase 06 — default v4 and release prep

Pending. Depends on phase 05.

## Phase 07 — v5 design-only handoff

Pending. Depends on phase 06.


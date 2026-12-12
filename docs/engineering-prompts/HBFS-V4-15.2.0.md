# Mellivora/OS 15.2.0 — HBFS v4 completion

Maintainer direction: complete and qualify HBFS v4 before starting v5. Current base
4a222bf (PR #8). Keep v3 read/write compatibility. No on-disk redesign or v5 work.
Do not change the release version or default new-install format until all gates pass.

## Evidence and defects
- Local v3 fault_inject_test passes fresh, repeated and manual guest runs, but
  strict fsck finds leaked blocks and mismatched free counts; a boot-only control
  is clean. CI's stateful runtime run fails writing after the injected fault clears.
- Audit journal begin (dirty marker error propagation), nested abort/commit,
  rollback retries, durable commit distinction, cache invalidation, bitmap and
  superblock restoration. Never clear a recovery latch just to pass a test.
  Reproduce with before/after strict fsck, fault budget sweeps and real guest tests.
- populate.py previously silently treated mismatched format magic as a new
  filesystem; preserve existing format by default and refuse explicit mismatches.
  Test with byte hashes. Do not auto-convert or overwrite user images.
- v4 writable journal, extent and checksum implementations exist. Verify actual
  source and test coverage, not stale read-only comments or feature claims.

## New v4 baseline evidence (2026-12-10)
Fresh v4 image: strict fsck clean. Ordinary guest boot and DHCP: successful.
Post-boot strict fsck: FAIL, commit record declares 0 records but holds 3.
The kernel commit layout and host reference differ: kernel writes the first
16-byte header CRC at offset 16; v4 reference/checker expects record count at
20 and whole-sector CRC at 24. Reconcile writer, recovery reader, checker and
reference protocol together. Review the kernel replay loop: it writes pre-images
before discovering a commit marker, unlike the reference's scan-before-undo.
Prove committed transactions survive replay, and distinguish abort from commit.
Do not merely alter the checker to silence the error. Re-run the v4 recovery
gate once this baseline passes. No v4 fault cycle was reached in this first run.

## Subsequent HBFS v5 direction (maintainer decision)
V5 is a separate architectural generation, primarily for scalable journaling
and removing the legacy 2 GiB ceiling. V4 already journals; v5 must advance
transaction durability, replay, log capacity and scalable metadata, not just
add journaling as a feature label. Existing STORAGE.md design is the starting
point: 64-bit addressing, block groups, extent trees, checksummed metadata,
and redundant superblocks. Target practical multi-terabyte volumes first;
retain theoretical limits as design targets, not tested capacity. Benchmark
large volumes and files, journal wraparound, recovery and allocation under
load. Keep other enhancements subordinate to these goals. No v5 implementation
in the 15.2.0 work package.

## Acceptance gates
1. Strict offline fsck before and after every fault cycle; zero warnings and
   zero errors, no leaked blocks, no shared blocks, accurate free counts.
   Check original file contents and directory entries after failed writes.
2. Complete v4 mount, refusal, checksums, extent creation/read/truncate/delete,
   format, reboot, repair, streams, ACL/xattrs, quota, compression, snapshots and
   encryption compatibility. Preserve documented unsupported combinations;
   never advertise unqualified features or relax validation.
3. Host journal boundary tests and 10,000 random iterations. Guest durability
   and Sett crash gates with old/new state and strict fsck after replay.
   Verify persistent I/O failure remains safely read-only until recovery.
4. Run complete strict CI on fresh v4 image and a v3 compatibility image.
   Audit image builder, installer ISO/lite ISO, upgrade path, offline tools,
   documentation and tests for v3-only assumptions. Default v4 for newly
   created system/installer images only after both matrices pass. Existing
   volumes retain their format; any migration is explicit, backed up, verified
   and reversible. Never auto-reformat or silently migrate.
5. Version 15.2.0 consistently after qualification. Stage exact-tag installer
   artifacts, independently boot/test on disposable disks, verify checksums.
   No push, tag, release, destructive migration or physical disk writes without
   maintainer approval. Evidence report must identify actual commands, failures,
   revisions, and gaps. Use focused commits and preserve existing worktrees.

Run the new gates first: python3 tests/test_hbfs_format_selection.py and
python3 tests/test_hbfs_v4_recovery.py (after make full).

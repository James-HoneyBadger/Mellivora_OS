# HBFS v5 — architecture handoff (design only)

Status: design notes for a later, separate effort. No v5 implementation belongs
on the 15.2.0 branch; HBFS v4 acceptance comes first. This document reviews
[docs/spec/STORAGE.md](../../spec/STORAGE.md) against the tree as it is today
and narrows the primary goals, the staged qualification, and the known
tradeoffs and unknowns.

## 1. Primary goals

1. **Scalable journal capacity.** v4's undo journal is 16 KiB (4 blocks × 4 KiB,
   32 sectors, ≤ 15 pre-image records). A large metadata transaction (a tree
   delete, a directory rewrite) overflows it and is refused. v5 must make the
   journal size configurable in the superblock, wrap it around correctly, and
   bound replay memory independently of journal size.
2. **Transaction ordering and durability.** v5 moves from undo (before-images
   replayed backwards) to the redo model STORAGE.md §5 specifies: record after
   images with per-record CRCs, write and flush a commit record, write home
   blocks, then retire the commit once every home block verifies. The "data
   before metadata" ordering rule from §5 is the invariant that makes an
   uncommitted transaction invisible.
3. **Reliable replay.** Replay must be idempotent (after images are safe to
   apply twice), must tolerate interruption during replay and re-recovery, and
   must distinguish a torn commit (discard, then let the `clean` flag decide)
   from a retired commit (skip). A replay that cannot proceed mounts the volume
   read-only and routes to the recovery console, never reformats.
4. **Removing the 2 GiB ceiling.** Block numbers, byte offsets, sizes and
   counters go to 64-bit; the whole-volume 64 KiB bitmap is replaced by
   per-block-group bitmaps; directories become a B+tree; the linear 455-entry
   directory and the single 128-sector bitmap are the ceilings being removed.

Everything else in STORAGE.md (compression, per-file encryption, quotas, ACLs,
snapshots, hard links, sparse files) is subordinate. It is specified so the
format has room for it, not so v5 must implement it all at once.

## 2. Ceilings in the tree today

| Quantity | Today | v5 target |
|---|---|---|
| Block number | 32-bit (`HBFS_TOTAL_BLOCKS equ 523179`) | 64-bit |
| Volume size | 2 GiB | 2^62 bytes (theoretical), staged tested sizes below |
| File size / offset | 32-bit dword in the directory entry and syscall ABI | 64-bit |
| Block size | 4 KiB only | 4/16/64 KiB per volume |
| Directory | linear blocks, 455 entries nominal | B+tree, 65 535 entries |
| Bitmap | one 64 KiB bitmap, 524 288 bits | one per block group (32 768 blocks each) |
| Journal | fixed 16 KiB, 32 sectors | configurable `journal_blocks`, wraparound |
| Superblock | one sector, CRC-32C at 76 | primary + verified secondary, 64-bit fields |

## 3. Device driver and ABI limits to lift

- `kernel/ata.inc` reads LBA48 identify (64-bit `ata_total_sectors`) but the
  read/write wrappers accept only a 32-bit LBA in EAX and zero the LBA48
  bytes 4–5, so the driver currently stops at 2^32 sectors (2 TiB at 512 B).
  v5 needs a 64-bit LBA path through every driver (ATA/ATAPI, AHCI, USB mass
  storage, virtio, DMA) and a bounds check against the full 64-bit device size.
- The syscall ABI passes file offsets and sizes in 32-bit registers. v5 needs
  64-bit offsets/sizes (e.g. EDX:EAX pairs or a packed-struct convention) and
  a documented `SYS_SEEK`/`SYS_STAT`/`SYS_FTRUNCATE` surface that stays
  compatible for callers that only ever use 32-bit values.
- `kernel.asm` geometry constants (`HBFS_TOTAL_BLOCKS`, `HBFS_DATA_START`) are
  assemble-time 32-bit; v5 geometry must come from the superblock at mount and
  be 64-bit throughout the allocator, the run lists and the cache keys.
- The partition reader (`vol_table`) already parses MBR and GPT; v5 volume
  addressing must be by partition start + block, never by a bare device LBA
  that assumes one filesystem per disk.

## 4. Journal design notes

- Size is a superblock field; the journal is a circular run of blocks with a
  wrap pointer. Record layout: `{magic, type, transaction id, length, payload
  CRC, ...}` followed by the after image, plus a commit record carrying the
  transaction id, record count and a whole-record CRC (the same "torn commit
  is not a commit" rule v4's commit record already uses).
- Checkpoint/replay: replay stops at the newest valid commit whose id matches
  the superblock generation. On wrap, the head must not overwrite the tail of
  an unretired transaction; the writer refuses (and splits or rolls back) when
  the live window would be destroyed.
- Bounded memory: replay holds at most one block of after images at a time, or
  a small window, never the whole journal. This is the property the staged
  tests must assert with a journal sized far larger than available RAM.

## 5. Crash-model invariants

1. A transaction that never committed leaves no trace: nothing is written to a
   home location before the commit record is durable.
2. A committed transaction survives replay: after images are applied
   idempotently, newest commit wins, and re-recovery after an interrupted
   replay reaches the same end state.
3. Data blocks are written and flushed before the metadata that names them.
4. Every metadata block and run carries a CRC; a mismatch refuses the read and
   marks the volume for repair.
5. A torn commit is discarded, never treated as a commit; a torn pre/after
   image stops replay rather than being applied as a guess.
6. A failure during replay leaves the dirty marker in place and the volume
   read-only until a later replay succeeds.

## 6. Staged sparse-image qualification

Sizes are practical staged targets, deliberately separate from the 2^62-byte
(4 EiB) theoretical volume goal. Each stage is a sparse raw image, built and
checked with the same tools, with a guest boot, a metadata workload, a
power-cut sweep and strict `fsck` before and after:

1. **64 GiB** — first stage where a 32-bit block number at 4 KiB would still
   fit; proves the 64-bit paths are actually taken and the bitmaps are not
   accidentally whole-volume.
2. **256 GiB** — exercises multi-block-group allocation and free-count
   aggregation across groups.
3. **1 TiB** — exceeds the 32-bit LBA/sector limit the ATA wrapper has today,
   so it forces the 64-bit LBA driver path.
4. **4 TiB** — multiple block groups with real fragmentation; snapshot and
   extent-tree retention under load.
5. **16 TiB** — the largest practical sparse-image target; journal wraparound
   and replay bounded-memory assertions.

The 4 EiB volume is a design target, never a tested capacity claim. No stage
may be reported as passing unless the image was actually built, booted, faulted
and `fsck`-clean; a skipped stage is a gap, not a pass.

## 7. Compatibility and migration

- v3/v4 volumes remain valid inputs. v5 is a distinct format with a distinct
  magic (`'HBF5'`); the kernel must keep the v3/v4 mount paths and refuse or
  read v5 only where explicitly supported.
- Migration, when it exists, is explicit, operates on a copy, preflights strict
  `fsck` on both sides, verifies contents, and keeps a rollback copy. Never
  automatic, never in place, never silent.
- Newly created volumes may default to v5 only after the v5 matrix passes, the
  same gate phase 06 applies to defaulting v4.

## 8. Tradeoffs and unknowns

- B+tree directories remove the entry-count ceiling but make the recovery
  checker substantially harder to write independently; the checker remains the
  reference implementation and must be written from the spec, not from the
  kernel, as `tools/fsck_hbfs.py` is today.
- 64-bit counters and block groups cost metadata space and complexity for
  volumes that are still mostly ≤ 2 GiB in practice; the block-group descriptor
  and per-group bitmaps are the accepted cost.
- Compression, per-file encryption and sparse holes are specified but deferred;
  their feature bits must reserve compat behaviour so a reader that does not
  implement them can still refuse safely.
- Unknowns to resolve during design: the exact syscall ABI for 64-bit offsets
  without breaking existing 32-bit callers; whether the cache key changes to
  `(volume uuid, block)` as STORAGE.md §6 says and what that costs on a single
  volume; and the replay window size that keeps memory bounded without
  throttling large transactions.

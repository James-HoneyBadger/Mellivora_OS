# Code Red remediation — Mellivora 15.2.0

**Verdict: HOLD.**

The three CRITICAL defects are reproduced, fixed and covered by gates that fail on
the previous code. The release candidate is not publishable, because two items
that only a human or a remote runner can produce are still outstanding: the UTM
manual acceptance matrix, and a green GitHub CI run on the candidate commit.
Nothing in this document claims otherwise. See
[Outstanding](#outstanding-and-why-the-verdict-is-hold).

| Item | State |
| --- | --- |
| HBFS repair integrity (CRITICAL) | Fixed, gated (`make check-repair-cases`, 12/12) |
| ATA / HBFS durability (CRITICAL) | Fixed, gated (`make check-disk-fault`, 0..25 write positions) |
| Live ISO artifact integrity (CRITICAL) | Fixed, gated (`make check-live-artifact`) |
| Integrated source review | One register-contract defect found and fixed |
| Repository / worktree reconciliation | Resolved; one patch archived, not integrated |
| GitHub CI | Candidate branch pushed, PR #9 open, run in progress |
| Comprehensive requalification | `make check-strict` on the final tree |
| UTM manual acceptance | NOT TESTED — needs a human on a Mac |
| Release artifacts | Rebuilt from a clean clone of the final commit |
| Local publication | None. No tag, no release, no upload |

---

## 1. What was actually broken

Each defect below was reproduced before it was fixed. The reproduction is stated
because a fix without a reproduction is a guess.

### D1 — a write that could not be made durable reported success (CRITICAL)

`hbfs_journal_commit` returns its outcome in the carry flag; it rolls the
transaction back, or latches the volume read-only, when it cannot log or cannot
write. Thirteen of its fifteen call sites threw that flag away. `hbfs_create`,
`hbfs_mkdir`, `sys_rmdir`, `chmod`, `chown`, `symlink`, `truncate`, `settime`,
`sys_defrag` and the directory-save paths all returned success for a change the
volume did not have.

Allocation is the destructive case: a block is handed out, written, and then
named by a directory entry — the "referenced but unallocated" shape that the
public Sett gate reported as `block 2724 marked allocated but unreferenced`.

- Reproduction: the new `make check-disk-fault` gate on the pre-fix journal code
  (with only the fault facility backported) leaves a free-count mismatch at write
  position 9, and at positions 10 and 11 `create` returns success for a file the
  journal rolled back — the guest reports `FI_SWEEP_FAIL D`.
- Fix (`74643c0`): propagate the flag at every commit site and every
  `hbfs_save_root_dir` caller; `sys_defrag` now aborts and restores the logged
  pre-image instead of committing after a failed superblock write.
- Why the fault needed a new facility: a budget-based I/O fault can only break
  the *first* write of a transaction, because the journal then marks the
  transaction failed and refuses the rest. `SYS_FAULTINJECT` op 6
  (`FI_OP_IO_AT`) lets ECX writes pass and fails the next EDX, so any single
  write of a create can be targeted.

### D2 — `repair` could not see a block with two owners (CRITICAL)

`repair` decided "blocks that two entries both name" arithmetically:

```
shared = claims - (allocated - leaks + missing)
```

Two claims on a block whose bit is clear look exactly like one claim on a clear
block plus one on a set block, so the arithmetic reports zero duplicates.

- Reproduction: a disposable image with two directory entries naming one block,
  whose bit is also cleared. `repair` printed `entries 3 blocks 5 leaks 1
  shared 0 …` and `REPAIR_FIXED`; offline `tools/fsck_hbfs.py --strict` on the
  result still said `block 500 owned by both`.
- Fix (`1751785`): the scan walks the tree a second time into a **zeroed**
  bitmap and increments `shared` when a claim finds its bit already set. That is
  independent of what the on-disk bitmap says, so the duplicate is visible in
  both directions. A shared block or a damaged entry still vetoes a fix.

The same audit found five more defects in the same tool, all fixed in that
commit:

- **v4 extents were treated as leaks.** A v4 extent entry's `block` field names
  the extent block, not the data range; the old walk claimed the extent block and
  its neighbours and left the real runs to be freed as "leaks" — data loss on the
  volumes that use extents. Extents are now claimed through the run list, after
  the extent block's CRC-32C verifies, and a torn v4 directory run is refused
  before it is parsed.
- **`hbfs_verify_run` clobbers EBX** (it uses it for the trailer pointer). The
  new extent claim read the extent block number back out of a clobbered register.
- **`repair_popcount` counted a v4 run trailer's CRC bytes as allocated blocks,**
  so every v4 volume appeared to have a dozen leaks.
- **Bounds and the rebuilt free count used the build's default geometry**
  instead of the mounted volume's.
- **The superblock free count was never compared with the bitmap,** so a volume
  whose count was wrong could be reported clean while fsck refused it.

### D3 — the live ISO gates rewrote the published disc (CRITICAL)

`check-live`, `check-install` and `check-ehci-kbd` depended on the `live` target,
which rebuilds `mellivora-live.iso` in place. Booting a *published* disc for a
gate replaced the bytes that its manifest and `.sha256` described.

- Reproduction: hash `7a6ecd3e…` before `make check-live`, `b698a634…` after,
  with `mellivora-live.iso.sha256` still naming `38e3dbbc…`. The only difference
  between the builds was the build timestamp.
- Fix (`e652f21`):
  - `tools/live_iso.py verify-published` proves the disc, its checksum and its
    manifest describe the same bytes and name the same source commit.
  - `gate-image` copies the verified disc, read-only, to
    `.build/live-iso/gates/current/` for the gates to boot. A tree with no
    published disc builds a candidate there — never at the published path — and an
    inconsistent published set is a refusal, not a rebuild.
  - `build_live_iso.sh` builds beside its output and moves it into place only
    after the boot record, kernel and archive verify, so a failed build no longer
    deletes the previous disc.
  - `make live` refuses to replace a disc that has a manifest.
  - `make check-live-artifact` and four new cases in `tests/test_live_iso.py`
    pin the rules: no gate command may mention the builder or the published path,
    an inconsistent set is refused, the gate copy is read-only and is replaced
    when tampered, and a build without inputs leaves the previous disc alone.

### D4 — ATA durability (CRITICAL, audited: no additional defect)

The write path was audited rather than assumed:

- `ata_write_sectors_raw` waits ready, checks `ERR`, checks `DRQ` before each
  sector's data phase, then waits for completion, issues `FLUSH CACHE`, and waits
  for completion again. Both waits are carry-checked, so "successful write" means
  the data phase finished *and* the device acknowledged the flush.
- `ata_wait_complete` polls `BSY`, then fails on `ERR` or `DF`, and times out
  after 0x100000 polls. Both waits now run on the **selected device's** own
  task/control ports (`ata_wait_complete` takes them from the device descriptor);
  before the consolidation it assumed the primary channel.
- The HBFS layer above it is where the defect was: the driver reported failure
  correctly and the filesystem threw the answer away (D1).

Evidence that the combination holds: `make check-disk-fault` fails each of 26
write positions in turn and requires the syscall to report the error or read back
the payload it claims, then requires an offline strict fsck to pass;
`tests/fault_inject_test.py` passes five sequential runs, twice inside one boot,
and once after a crash-and-recover cycle, with strict fsck clean each time;
`check-sett-crash` (18 injectable points) and `check-durability` (8 power-cut
iterations over five workloads) pass; `tests/test_hbfs_repair.py` includes an
`interrupted-fix` case that kills the repair mid-write and requires the replay to
leave a mountable volume.

### D5 — `hbfs_journal_begin` clobbered registers it documents as preserved (HIGH)

The routine's header promises that every register survives, and a caller that has
just computed a block number keeps it in EAX across the call. The superblock
write inside destroyed EAX, EBX, ECX and EDX. Fixed in `a95f90a` with
`pushad`/`popad` (which does not touch the flags, so the carry flag still reports
the marker write). A v1 volume also left the carry flag set on return, which the
same fix removes.

### D6 — the repair gate's own fixture was racy (HIGH, test integrity)

`check-repair` freed the first allocated block to create a leak. On a reused
image the guest's own boot write claimed that block, leaving two owners and a
legitimate `refusing to fix`, which made one real failure look like flakiness.
Fixed in `8bda852` by freeing the last allocated block instead. Never weakened:
the gate still requires the repair to run.

---

## 2. Gates added, and why they would have caught this

| Gate | What it proves | Fails on previous code |
| --- | --- | --- |
| `make check-disk-fault` | a create that cannot be made durable reports the error, at every write position | yes (`FI_SWEEP_FAIL D` at 10 and 11) |
| `make check-repair-cases` | 12 fault cases: report, refusal or fix must agree with offline strict fsck | yes (`shared 0` + `REPAIR_FIXED`) |
| `make check-live-artifact` | published disc, checksum and manifest describe the same bytes | yes (hash changed by `make check-live`) |
| `tests/test_live_iso.py` (4 new cases) | no gate may rebuild the disc; inconsistency is a refusal | yes |

`make check-repair-cases` and `make check-disk-fault` are part of `make check`,
so `make check-strict` runs them.

---

## 3. Verification {#verification}

<!-- VERIFICATION -->

---

## 4. Repository and worktree reconciliation

Four checkouts were examined (`/Users/daddy/Mellivora-HBFS-v4`,
`/Users/daddy/Developer/CodeRed-20261210/Mellivora_OS`, and two older
qualification trees).

| Checkout | State | Disposition |
| --- | --- | --- |
| this tree (`release/qualification-15.2.0`) | all fixes, gated | candidate, pushed as `qualification/15.2.0-candidate` |
| `Developer/CodeRed-20261210` at `4a222bf` | clean tree, one unique uncommitted patch | patch archived, **not** integrated — see below |
| portfolio-audit `bhive` changes | already in this history as `c74da94` | duplicate, archived for the record |
| older qualification trees | superseded by `6a859b4`, `8e5ebbc` | no unique work left |

The archived patch (`docs/release-15.2.0/archive/codered-20261210-hbfs-begin-marker.diff`)
makes `hbfs_journal_begin` fail when the opening marker cannot be written, and
makes `hbfs_journal_abort` prove by superblock readback that no transaction
started before clearing in-memory state.

**Why it is not integrated.** The design already tolerates a lost opening marker:
HBFS writes through (the payload is written before it is named), the pre-images
in the log are only for undo, and replay is skipped when the on-disk
`JRNL_STATE` is 0. `make check-disk-fault` fails the opening marker write
(position 4) and the volume still passes strict fsck. The patch is genuine
defence in depth for an *ambiguous* write, not a fix for a demonstrated defect, and
integrating it late in qualification would add untested state to the abort path. It
is preserved, referenced here, and left for 15.2.1.

The duplicate `bhive` patches were already present as `c74da94`, so nothing was
lost by discarding them.

---

## 5. GitHub CI

The failing run was `48569190475` on PR #8 (`maintenance/hbfs-recovery-20261209`,
commit `4a222bf`): 18 of 19 steps passed — including strict fsck, the v4 checksum
and refusal gates, runtime assertions, and the 100 MB heap gate — and `Run test
suite` failed with exit code 2.

Two conclusions, in order of importance:

1. **The failure is D1.** `check-runtime`'s fault injection reported
   `FAULT_FAIL write after clear failed`: a write that the fault injector broke
   was reported as durable. That is exactly the carry flag thrown away at the 13
   commit sites, and it is the defect `make check-disk-fault` was written for.
2. **The benchmark step is not the failure.** `Run benchmark regression checks`
   passed as a *step*; the threshold comparisons are `continue-on-error` and
   measure host timing on a shared runner. Host timing is not a release gate for
   this project, and the numbers are recorded in the run's artifacts rather than
   used to fail the build.

The candidate was pushed to
`HoneyBadgerUniverseLLC/Mellivora_OS` as `qualification/15.2.0-candidate` and
opened for review as PR #9 (no merge, no release). The run on that PR is the
evidence this section waits on.

---

## 6. Release engineering

<!-- ARTIFACTS -->

Publication rules now enforced by the tree, not by memory:

- The published live disc cannot be overwritten by `make live`; only
  `make live-publish` writes there, and it verifies before it moves.
- The gates boot a read-only copy, so qualifying a disc cannot change it.
- `verify-published` refuses a disc, checksum and manifest that disagree.

No tag, no GitHub release and no upload was made. The public 15.1.1 release is
untouched.

---

## 7. Outstanding, and why the verdict is HOLD

1. **UTM manual acceptance has not been run.** Every row of
   [UTM-QUALIFICATION.md](UTM-QUALIFICATION.md) is NOT TESTED. It needs a Mac with
   UTM, a physical keyboard and a person. The automated equivalent (the EHCI gate)
   passes, but it is not the same machine.
2. **GitHub CI has not yet reported green on the candidate commit.** See §5.
3. **Two MEDIUM defects are documented and accepted** in
   [KNOWN_ISSUES.md](../KNOWN_ISSUES.md): a directory whose own block is lost is
   refused rather than repaired (safe, but the leaked count it reports is
   inflated), and a persistent I/O failure latches the volume read-only until
   remount.
4. **The archived `hbfs_journal_begin` patch is not integrated** (§4).

None of these is a reason to believe the tree is incorrect. All of them are a
reason not to call it released.

---

## 8. What a human still has to do

1. Run [UTM-QUALIFICATION.md](UTM-QUALIFICATION.md) end to end and fill in the
   table.
2. Confirm CI is green on `qualification/15.2.0-candidate` (PR #9).
3. Decide the fate of the archived begin-marker patch — 15.2.1 is the natural
   place.
4. Approve publication explicitly. Nothing is published yet.

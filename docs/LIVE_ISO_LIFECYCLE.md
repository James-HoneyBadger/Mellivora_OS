# Automatic live ISO lifecycle

Status: implemented. `make live-publish` builds, gates and atomically replaces
the live optical disc from the current source, and refuses to promote anything
it could not validate. The manual `make live` behaviour is unchanged.

## Why

`mellivora-live.iso` is a build product of the whole tree: the kernel and its C
module, the boot loader, every user program, the archive builder, the ISO
builder, the toolchain selector and the Makefile. Before this mechanism an
image could only be trusted because a person remembered which tree produced it.
A stale disc, a disc tested and then rebuilt, or a disc from a tree that changed
mid-build all looked identical to a good one.

[tools/live_iso.py](../tools/live_iso.py) makes the replacement operation
mechanical and auditable.

## What publish guarantees

1. **Source identity.** A fingerprint over every tracked and untracked
   non-ignored file (path plus content hash, sorted) is taken before the build.
   A deleted or renamed source changes it, because the listing changes.
2. **Staged build.** The candidate is built with
   `make live LIVE_ISO=<candidate> LIVE_ARC=<candidate archive>`; the tool first
   proves the override is honoured (`make -n live LIVE_ISO=...`). The published
   file is not the build output while it is being produced.
3. **No orphaned programs.** The staged `programs/*.bin` set is compared with
   the Makefile's own list (`make live-programs`). A binary whose source was
   deleted or renamed would otherwise keep shipping, because the archive
   builder lists the directory. Publication fails and names the orphans.
4. **Genuine gates, no skips.** `tests/test_live.py`, `tests/test_install.py`,
   `tests/test_ehci_keyboard.py` and `tests/test_capacity.py` run against the
   exact candidate bytes. `LIVE_ALLOW_SKIP`, `INSTALL_ALLOW_SKIP` and
   `CAPACITY_ALLOW_SKIP` are removed from the environment and a missing gate
   file is an error, so "skipped" can never read as "passed". QEMU is required.
5. **Bytes that did not move.** The candidate is hashed before and after the
   gates; a change rejects publication.
6. **No stale promotion.** The source fingerprint is recomputed after the
   gates; if the tree changed during the run the build is refused.
7. **Serialised publication.** An exclusive lock
   (`.build/live-iso/publish.lock`, `flock` on POSIX) means a second invocation
   exits with code 6 instead of racing the first.
8. **Atomic replacement.** The validated image is copied next to the published
   path, re-hashed, and moved into place with `os.replace`; the checksum and
   manifest are written the same way. Readers see the old image or the new one,
   never a partial file.
9. **History.** Every published image is kept, with its manifest and gate logs,
   under `.build/live-iso/generations/<UTC stamp>-<fingerprint prefix>/`. The
   previous validated image therefore survives a later failed build, and
   `--keep` bounds how many generations remain. An image already at the
   published path that no generation owns - a disc built by hand with
   `make live` before the first automated run - is copied aside into a
   `<stamp>-legacy-<hash>` generation instead of being overwritten silently.

## Commands

```bash
make check-live-iso          # publication rules only (no QEMU, about a second)
make live-inputs             # print the live target's prerequisites
make live-publish            # build + all gates + atomic replace
make live-status             # published hash, manifest summary, newer source?
make live-validate LIVE_VALIDATE_ARGS="--iso /path/to.iso"
make live-watch              # debounced watcher (starts in the foreground)
make live-watch-stop         # stop it
python3 tools/live_iso.py fingerprint
```

Direct equivalents:

```bash
python3 tools/live_iso.py build [--clean] [--iso PATH]
python3 tools/live_iso.py validate --iso PATH [--no-capacity]
python3 tools/live_iso.py publish [--clean] [--keep N]
python3 tools/live_iso.py status [--json]
python3 tools/live_iso.py watch [--debounce SECONDS] [--interval SECONDS] [--stop]
```

Exit codes: `0` success, `2` precondition, `3` build failure, `4` gate failure,
`5` stale source or a candidate that changed, `6` the lock is held. `--clean`
builds in a detached `git worktree` of `HEAD` and is therefore only available on
a clean tree; CI and release use it. In-place builds reuse the existing object
cache, which is what an actively edited checkout wants.

`validate --no-capacity` exists to re-check a specific file quickly. `publish`
has no such switch: an image that was not run through the capacity matrix is
not published.

`tests/test_live_iso.py` proves the rules that decide *whether* a disc reaches
the published path - fingerprint tracking including deletion, lock exclusivity,
the missing-gate preflight, orphan detection, failure leaving the published
image untouched, and a successful atomic promotion with generation retention -
with the build and gates injected, so it needs no hypervisor. It also
proves a tree that moves between the first and second fingerprint is refused
rather than promoted, and `make check` runs it.

## Testing never touches the published disc

The QEMU gates used to depend on the `live` build target, so running
`make check-live` rebuilt `mellivora-live.iso` in place. A qualified disc -
with a manifest and checksum describing it - was replaced by an unqualified
build whose only difference was its build timestamp, and the checksum on disk
then described a file that no longer existed. That is a real failure of this
lifecycle, and it is what the targets below exist to prevent.

- `make live-gate-image` (`live_iso.py gate-image`) verifies the published set
  and copies the image, read-only, to
  `.build/live-iso/gates/current/mellivora-live.iso`. The gates boot that copy.
  - A published image whose checksum or manifest disagrees is a refusal, not a
    rebuild: nothing that consumes the artifact should ever be handed bytes the
    provenance does not describe.
  - A tree with no published disc at all builds a candidate into the same
    read-only path. The published path is never written by a test.
  - A tampered gate copy is replaced from the published image on the next run.
- `make check-live-artifact` (`live_iso.py verify-published`) proves the three
  published files describe the same bytes: the image's hash matches
  `mellivora-live.iso.sha256` and the manifest's `iso.sha256`/`iso.size_bytes`,
  and the manifest names the source commit. `make check-live-iso` runs it too
  whenever any of the three files exists.
- `install/tools/build_live_iso.sh` builds beside the output and moves it into
  place only after the El Torito record, kernel and archive verify, so a failed
  build leaves the previous disc exactly as it was instead of deleting it.
- `make live` refuses to replace `mellivora-live.iso` while a manifest exists.
  Use `make live-publish` to replace a published disc, or
  `LIVE_ALLOW_OVERWRITE=1` for a scratch build that is not meant to be shipped.

`tests/test_live_iso.py` pins each of these: `make -n check-live`,
`check-install` and `check-ehci-kbd` may not mention the ISO builder or the
published path; an inconsistent published set is refused; the gate copy is
read-only and is replaced when tampered; and a build without inputs leaves the
previous disc and no staging file behind.

## Automatic triggers

Three supported ways to keep the disc in step with the source, in increasing
automation:

- **Manual:** run `make live-publish` after a meaningful change set. This is
  the documented default and the only one required.
- **Local watcher:** `make live-watch` (or the VS Code task *Live ISO: start
  watcher*) polls the source fingerprint and publishes once edits have been
  quiet for the debounce window (default 120 s). It never boots QEMU on a
  keystroke, the interval is a cheap hash walk, and *Live ISO: stop watcher*
  ends it. The PID lives in `.build/live-iso/watch.pid`; a log is appended to
  `.build/live-iso/logs/watch.log`. A failed publish leaves the previous image
  untouched and is retried only when the source changes again.
- **CI:** `.github/workflows/live-install.yml` runs
  `python3 tools/live_iso.py publish --clean` on pushes to `main` and on pull
  requests, and uploads `mellivora-live.iso`, its checksum and manifest only
  after every gate passed. `.github/workflows/release-iso.yml` builds the live
  disc for the explicitly requested tag and attaches it to the existing release
  alongside the installer discs.

VS Code tasks (`.vscode/tasks.json`) cover build, validate, publish (in-place
and clean), status, and watcher start/stop. That directory is ignored by this
repository's `.gitignore`; the task definitions are convenience for a local
checkout, and this document is their source of truth.

## Provenance manifest

`mellivora-live.manifest.json` (and the copy inside each generation) records:

| Field | Meaning |
| --- | --- |
| `iso.sha256`, `iso.size_bytes` | the validated bytes that were published |
| `source.commit`, `source.branch`, `source.dirty`, `source.dirty_files` | the tree state, including uncommitted files |
| `source.fingerprint`, `source.fingerprint_algorithm` | identity of the inputs |
| `build.mode`, `build.argv`, `build.exit`, `build.duration_s`, `build.log` | how the candidate was made |
| `toolchain`, `host` | NASM, xorriso, Python, C compiler, QEMU, platform |
| `gates[]` | each gate's argv, exit code, duration and log path |
| `qualified` | true only when every gate ran and passed |
| `previous_published_sha256`, `previous_generation` | what was replaced |
| `started_utc`, `finished_utc` | UTC timestamps |

The manifest describes a build; it does not claim the image is reproducible
byte-for-byte. Two builds of one commit produce identical archive contents -
the build log records the archive's file count and CRC-32C - but xorriso
records each staged file's timestamp, so the ISO bytes differ between runs even
with `SOURCE_DATE_EPOCH` set. The published SHA-256 therefore identifies the
exact attached artifact rather than a rebuild; the release workflow uploads
that artifact and its checksum together.

## Restoring an earlier image

```bash
cp .build/live-iso/generations/<stamp>-<fp>/mellivora-live.iso mellivora-live.iso
```

The generation directory holds the same manifest and `SHA256SUMS` that were
published, so the restored file can be checked before use. The user-tested
baseline image is kept separately under `.build/iso-baselines/` with its own
provenance JSON; it is never deleted by publication.

## Limits

- The gates need QEMU and take real time (the capacity matrix installs at every
  supported size up to the 2 GiB ceiling); publication is minutes, not seconds.
- `--clean` requires a clean tree. An in-place publication records
  `source.dirty: true` and the dirty file list in the manifest rather than
  pretending the disc corresponds to a commit.
- The fingerprint hashes source content, not the host toolchain. A toolchain
  change alone does not trigger a rebuild; the manifest records the versions
  used.
- No binary disc is ever committed: `*.iso`, the manifest and the checksum file
  are ignored, and CI uploads them as artefacts.

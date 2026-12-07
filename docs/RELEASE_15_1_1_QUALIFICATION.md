# Mellivora/OS 15.1.1 — release qualification record

Status: in progress. Local targeted checks passed; full exact-candidate CI and owner approval remain required.

This record distinguishes four kinds of evidence:

- **static** — host-only checks that never boot an emulator (contracts,
  manifests, generated files, sample syntax).
- **host** — host build-time measurements (advisory on shared runners).
- **QEMU** — tests that boot the machine under QEMU.
- **physical** — real-hardware checks the owner runs; none are claimed here.

## Candidate

- Branch: `release/prep-15.1.1`
- Candidate commit: `2d768d4` (the exact published SHA is reported after full
  CI and owner approval).
- Working tree is clean except the two carried-over workbench files
  (`RELEASE-HANDOFF.md`, `.github/prompts/`).
- `v15.1.0` tag: `14de75846e8fee4b709e838aca6201ef9c36e198`

## 1. Guest latency and footprint gate (the blocking regression)

The CI runs 47609460533 and 47605601519 both failed at `make check-strict`,
stopping at `check-perf`:

| metric | recorded baseline | CI candidate | verdict |
| --- | --- | --- | --- |
| syscall cycles | 478 | 1040 | REGRESSED (limit 717) |
| yield cycles | 31694 | 86725 | REGRESSED (limit 47541) |
| fork+exec+wait cycles | 77114710 | 108621891 | passed (limit 2x) |
| idle footprint | 8320 KB | 8320 KB | passed (limit 16384 KB) |

### Root cause

The baseline was recorded 2026-10-26 on a different host and QEMU than the
shared runner, and the kernel code that the measurements exercise is
unchanged in the measured paths according to the earlier source comparison; version strings in
`kernel/syscall.inc`, `kernel/data.inc`, `kernel/burrows.inc` and
`kernel/sshd.inc` changed. TSC cycles are not a portable unit across
emulators and hosts, so an absolute-cycle baseline cannot stand on a shared
runner.

Interleaved A/B on one host (QEMU 10.0.3, Apple Silicon), 12 runs each,
candidate vs `v15.1.0`:

- syscall best/median: candidate 237–542, control 239–524 (median ~248 vs ~250)
- yield median: candidate ~24900, control ~24900
- fork+exec+wait: candidate 40–65 M, control 40–62 M

The distributions overlap; there is no code regression.

### Fix

`tests/bench_guest.sh` now supports an A/B control mode (`--control IMG`) that
boots the candidate and a control image alternately on the same host and
emulator, and gates on the median per-pair ratio (1000 = parity). Pairing each
candidate boot with the adjacent control boot makes the comparison robust even
on a busy profile machine, where separate medians can still diverge by 2x. The
recorded-baseline mode remains the developer form. Both modes keep the portable
gates (idle footprint < 16 MB, plausible cycle counts, ~50-tick calibration)
and now boot a private disk copy and verify the source hash before and after.

CI builds `v15.1.0` in a worktree and runs `make check-strict` with
`PERF_CONTROL_IMAGE` set. The nightly clean regression does the same.

### Deliberate-regression validation

A fixture image with a 300-iteration busy loop added to the syscall path is
rejected by the A/B gate (syscall ratio 2489 against the 1500 limit), while
yield (1002) and spawn (904) stay accepted; the unmodified candidate passes
(syscall ratio ~1262). The old `benchmark/guest-p4.txt` is kept as historical
evidence; it is no longer the comparison the gate uses.

## 2. BHive directory browser

The carried-over patch is completed and committed with a strict regression
(`tests/test_bhive.py`, wired into `make check` as `check-bhive`):

- independent slot index (SYS_READDIR returns the size in ECX, not the next
  index), skipping free and stream slots;
- window count rendered from the same digits as the serial marker;
- F5 refresh and selection delivered reliably (the desktop input loop drains
  the shared key queue while a sleeping focused app is away, so BHive now polls
  without sleeping first, like bterm/bforager);
- long names clipped to the visible width; path buffer bounded; direction flag
  cleared across `rep movsd`.

Qualified on a disposable copy with the source hashed before and after:

- fresh source root has 51 entries; after boot the guest has 53 (`sett.bin`,
  `sett.bak`, created by the Sett service at boot — determined from the guest
  disk, not assumed);
- BHive reports 053, matching the shell's independent `dir` total;
- an empty directory and a 120-character name are listed (count 055);
- screenshot verified readable: path, `Items: 053`, type markers, selection
  highlight and footer all render.

## 3. Image isolation and strict skip policy

- `tests/test_desktop.py` and `tests/bench_guest.sh` now boot a private disk
  copy and verify the source hash before and after; the desktop suite also
  removes its work directory.
- `tests/test_bhive.py` copies the image and verifies the source hash.
- Every functional gate skips only when QEMU is missing **and** its
  `*_ALLOW_SKIP` variable is 1; `check-strict` sets `CHECK_ALLOW_SKIP=0`, so no
  functional gate can silently skip in CI. The only `continue-on-error` in CI is
  the explicitly advisory host build-time benchmark, which remains advisory.

## 4. Static and host gates (run locally)

- `make lint` — PASS (contracts, manifests 14/14, docs 58, font, command table,
  glyphs, doc claims, nasm-lint).
- `make check-parity` — 21 passed.
- `make check-app-catalog`, `make check-launcher-catalog` — PASS.
- `make validate-version` — OS v15.1.1, shell v15.0.
- `make check-samples` — PASS after declaring `putchar` in the canonical C89
  sample (newer clang treats implicit declarations as errors).

Host-portability fixes that unblocked the strict gate outside Linux CI:

- `tools/crash_inject.py` and `tests/test_sett_crash.sh` used GNU `cp
  --sparse`; they now use reflink/sparse on Linux and `cp -c` on macOS.
- `tools/hbpkg.c` only enabled its host build on `__linux__`; it now also does
  on `__APPLE__`, with `_DARWIN_C_SOURCE` for `O_NOFOLLOW`.
- `tests/test_build.sh` kept a stale 2 MB kernel limit (the window is now 4 MB)
  and read only half of a 32-block subdirectory when checking that guest files
  survive `make full`.
- `tests/test_hbfs.py` rejected the HBX/PE fixtures whose `MVBX`/`MZ` headers
  are the point of the loader gate they exercise.

No gate threshold was loosened: each fix corrects a host assumption or a stale
constant, and the gates still run and pass.

## 5. QEMU gates (run locally)

`make check-strict CHECK_ALLOW_SKIP=0 PERF_CONTROL_IMAGE=/tmp/mellivora-control/mellivora.img`
is the gate. Results are recorded when the run completes; the exact transcript
is kept with this record.

## 6. Remaining risks and owner-only checks

- Exact-candidate CI must be green before merge or publish; the runner's
  `ubuntu-latest` QEMU differs from the local QEMU used here.
- Physical-hardware qualification (install from the ISO onto real media, real
  hardware boot) is owner-only and not claimed.
- No sanitizer claims: the `sanitize` target is a documented alias for a clean
  regression build; no sanitizer instrumentation exists.

## Commands

```text
make full
make lint
make check-parity
make check-app-catalog check-launcher-catalog validate-manifest
make validate-version
python3 tools/check_samples.py
make check-strict CHECK_ALLOW_SKIP=0 PERF_CONTROL_IMAGE=/tmp/mellivora-control/mellivora.img
make check-bhive CHECK_ALLOW_SKIP=0
```

# Mellivora OS — Browser Edition

A same-origin static page that boots the real Mellivora kernel in [v86].
No accounts, no telemetry, no external CDN, no network relay, no automatic
uploads, and no host disk access. The machine is **ephemeral by default**; the
optional "Keep changes" checkbox persists the disk in this browser's own
storage only.

## Status: not yet bootable — blocked on the CPU floor, not on the harness

The independent feasibility probe recorded in
[`docs/ai-prompts/live-install/05-browser-edition.md`](../docs/ai-prompts/live-install/05-browser-edition.md)
shows the kernel reaches the core device, PMM and heap initialisation, and
then correctly refuses to run:

```
CPU_UNSUPPORTED: Mellivora needs a Pentium 4 or later (fxsr+sse+sse2); found family 6 model 7 - halting
```

v86's CPU advertises family 6 model 7 with `fxsr=1 sse=1 sse2=1` — every
feature the kernel's floor actually needs — but the kernel's `cpu_require_pentium4`
also requires family >= 15 as a proxy for those features, so it refuses the
part on family alone. The refusal is deliberate and preserved: the kernel must
never spoof capability or run with missing instructions. The measured bits and
the decision are recorded in [CPU-COMPAT.md](CPU-COMPAT.md); changing the floor
from family to feature-set is a maintainer policy call, not yet made. Until
then the page reaches the kernel and stops at `CPU_UNSUPPORTED`, which is the
correct, honest behaviour.

## Layout

```
browser/
  index.html            the page
  browser-edition.js    v86 harness (Start / Reset / fullscreen / keyboard /
                        status / persistence / download)
  browser-edition.css   restrained, high-contrast styling
  vendor/v86/           pinned v86 build (not committed; see below)
  vendor/bios/          pinned SeaBIOS + VGA BIOS (not committed)
  mellivora.img         the payload to boot (not committed)
  README.md
```

## Local setup

```sh
# 1. Fetch and pin the emulator (exact version and integrity recorded below).
npm pack v86@0.5.494                       # -> v86-0.5.494.tgz
tar -xzf v86-0.5.494.tgz -C package
mkdir -p browser/vendor/v86 browser/vendor/bios
cp package/build/libv86.mjs package/build/v86.wasm browser/vendor/v86/
cp package/package.json package/LICENSE browser/vendor/v86/

# 2. Extract the firmware the pinned v86 revision ships.
#    SeaBIOS and the VGA BIOS are embedded in the v86 wasm at this revision;
#    the probe extracted them with the same tooling v86 documents. Pin their
#    sha256 below once extracted.

# 3. Put the disk image the machine should boot next to the page.
cp ../mellivora.img browser/mellivora.img

# 4. Serve the page from a local static server (any static server works).
python3 -m http.server 8000 --directory browser
# then open http://127.0.0.1:8000/
```

## Pinned dependencies (record before redistribution)

- **v86**: `0.5.494`, npm integrity
  `sha512-ADC7I/RMC7u/FSgYv8d68I3DkL2+drxalZsjMXKqJ/XIbM62KvHvk4mFAjavloQSH0svkFY72EUzg5RM34BQug==`,
  upstream commit `3d290f2fcdde31e41a70374fc87fc6ba19bc6849`, license: BSD-2-Clause.
- **SeaBIOS** and **VGA BIOS**: the revisions embedded in that v86 build; sha256
  to be recorded alongside the extracted files.
- **Mellivora payload**: the repository's own image; its sha256 is produced by
  the build (`make full` / `sha256sum mellivora.img`).

Every file must be checksummed and its license and source URL recorded before
the page is published anywhere.

## Requirements before publishing

These are release gates, not aspirations:

- serial shell marker `MELLIVORA_BOOT_OK` reached with no CPU exception,
- a real native application runs and filesystem operations work,
- the kernel's Pentium 4 floor is honoured — never spoofed or bypassed,
- the emulator, firmware and payload are pinned with checksums and license
  provenance,
- the page is served same-origin and respects GitHub Pages file-size and
  bandwidth limits (the raw 2 GiB image does not; a smaller file-level live
  payload is the intended path),
- startup and memory are measured,
- Chromium, Firefox and Safari all pass.

No push, deployment or release without maintainer approval.

[v86]: https://github.com/copy/v86

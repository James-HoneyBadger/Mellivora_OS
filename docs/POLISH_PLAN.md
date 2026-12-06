# Mellivora/OS — consolidation and polish

## Scope

Make the existing BIOS-bootable 32-bit x86 workstation pleasant to install,
use, maintain and develop for. Preserve the independent OS, HBFS and syscall
compatibility. A Windows 2000-class functional goal is inspiration, not a
claim of compatibility or readiness. Defer new architectures and broad
feature additions until the existing system is qualified.

## Baseline (December 5, 2026)

Reviewed main at 953e021, release v15.1.0, the build and regression drivers,
firewall implementation, installer documentation, generated API contracts
and CI evidence. The tree has 842 tracked files. Approximate source line
counts (including comments and vendored material): programs 134,306,
kernel 118,022 and c 24,182. shell.inc and burrows.inc exceed 12,000 and
11,000 lines respectively. Size is a maintenance signal, not a defect count.

- Generated syscall JSON and Markdown agree: 210 calls, highest number 209.
- All 14 application manifests validate; parity scorecard tests pass (21).
- Scorecard says 10 pass and 4 partial. This is evidence-in-tree, not proof
  that all current runtime tests passed.
- Nightly debug-bounds run 47586051734: runtime cases passed, but the
  two-VM gate expected no firewall rules and found one. The runtime suite
  had deliberately written rules to the shared image. A disposable runtime
  copy is now implemented (35d2201), syntax and copy isolation tested.
  Full QEMU regression and repeat-run evidence remain pending.
- Cold shared runners differ from the warm benchmark baseline. CI already
  treats these measurements as advisory, not a functional pass.
- The make sanitize target sets KERNEL_DEBUG_BOUNDS, but that symbol is
  not consumed by the reviewed kernel source. This is not a sanitizer.
- The documented ISO is an installer, not a live system. Do not describe
  it as live until that separate boot path is implemented and tested.
- Long-duration containment, crash recovery, real hardware coverage and
  guided first-run installation remain open.

## P0 — make the existing build trustworthy

1. Separate pristine build images from disposable runtime, installer,
   persistence, repair and crash-test fixtures. Keep intentional stateful
   sequences together. Verify input SHA-256 before and after each suite.
   Reproduce the firewall failure with the exact commit and prove both
   test orders pass; repeat twice. Do not remove deny/allow assertions.
2. Create a strict release gate with no emulator skips. Separate fast
   host checks, boot/workflow checks, nightly reliability and hardware
   evidence. Record toolchain, QEMU profile, seed, commit, elapsed time,
   transcript and failed case. Fail on unexpected kernel faults.
3. Add an actual debug-bounds instrumentation contract or rename the
   target to describe what it does. Cover syscall pointer/length checks,
   allocator metadata, queue indexes and kernel/user boundaries. Keep
   normal and debug builds in distinct output trees.
4. Measure warm and cold performance separately; establish per-profile
   baselines before applying thresholds. Do not suppress regressions.
5. Rework the parity generator so source/test presence, last passing
   workflow, and hardware evidence are separate fields. Unknown is not
   pass. Preserve the fourteen user jobs.

Exit: fresh checkout build, lint, contract tests, strict boot, all
regressions and ISO installer pass on Linux CI. No state leaks. A failing
test is reproducible from its saved transcript.

## P1 — install, recover and use the machine

- Simplify the boot/installer flow: identify target disk, capacity,
  existing partitions, destructive consequences and an explicit
  confirmation. Preserve read-back verification. Test cancellation,
  wrong disk, small disk, interrupted write and successful reboot using
  synthetic media only.
- Separate installer ISO, optional live session and installed image.
  For live mode use a deliberate read-only base plus temporary writes;
  never claim the current installer is live.
- First-run account, clock, network, preferences, first logon and a
  usable Burrows desktop; keyboard and mouse throughout. Clean shutdown,
  reboot, safe mode and a recovery console must be discoverable.
- Desktop: consistent Contemporary Classic spacing, controls, fonts,
  focus and shortcuts. Test at 640x480, 800x600 and 1024x768. Exercise
  file manager, editor, terminal, application switching, clipboard,
  error dialogs and accessible keyboard-only navigation.
- Package lifecycle: preview contents/dependencies, install, launch,
  upgrade, uninstall, retain user data by choice, refuse malformed and
  incompatible packages. Add a small curated default app set rather
  than presenting hundreds of utilities at first launch.

Exit: clean disk install-to-desktop and recovery journeys pass in QEMU
without manual image editing; a user can complete them from the guide.

## P2 — maintainability and security

- Map kernel modules, entry points, dependencies and calling conventions.
  Split shell.inc by command family and burrows.inc by compositor,
  window management, desktop shell and applications, in small
  behavior-preserving commits. Add tests before moving code. Avoid a
  wholesale rewrite or automatic assembly-to-C conversion.
- Preserve syscall numbers, ABI, boot formats and disk compatibility.
  Generate API references and validate assembly/C interfaces; use
  freestanding C for suitable new bounded, testable logic.
- Inventory all applications and manifests: shipped, experimental,
  reference-only or deprecated. Identify shared code and overlapping
  utilities. Maintain a supported core and a separate extras catalog.
- Review HBFS v3/v4 transaction ordering, mount refusal, ACL enforcement,
  symlink/path traversal, quotas, repair and power-loss recovery.
- Review user/kernel memory isolation, service privileges, firewall,
  authenticated remote administration, SSH keys, randomness, TLS
  validation and credential handling against HBSS. Retain secure
  defaults, least privilege and explicit local exposure.
- Review third-party dependencies, licenses and provenance. Use
  synthetic fixtures and private reporting for security findings.

Exit: unchanged ABI conformance, filesystem and negative security gates
pass; each module has a clear owner, contract and regression coverage.

## P3 — HB Universe interoperability and developer experience

- Use existing HTTP client for a read-only HB Link room/presence test
  against the Mac. Add native bounded messaging and verified file
  transfer with explicit destination and no overwrite. Qualify all
  four-node directions before advertising support.
- Keep authenticated SSH/management separate from the room relay;
  never expose the Mac's private Continuum archive or credentials.
- Provide native NASM and C SDK templates, versioned syscall contract,
  package examples, debugger workflow and one reproducible hello-world
  journey. Cross-check the HB_Link SDK copies against the OS.
- Add a native Life worker after messaging/file transfer pass. Compare
  every stripe against the reference; retain local computation if
  communication fails. No performance claim before measuring.

Exit: native QEMU Mellivora peer exchanges verified messages and files
with the Mac and both other OSs; SDK app builds, installs and runs.

## P4 — releases and long-run confidence

Run real hardware qualification separately from QEMU. Record exact
tested machine, media and driver limitations. Run 24-hour containment,
SMP and crash campaigns from the existing roadmap; publish evidence
rather than advancing the scorecard by inference. Produce reproducible
ISO/image checksums, concise release notes, upgrade/recovery guide and
real screenshots. No release tag without maintainer approval.

## Working method

Keep main recoverable. One focused commit per defect or refactor; no
new feature wave until the relevant gate passes. Update the user guide
and qualification record alongside changes. Prefer a small stable OS
over a longer feature list. This plan complements ROADMAP.md and
supersedes feature expansion as the near-term priority.

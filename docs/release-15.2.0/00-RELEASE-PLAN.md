# Mellivora/OS 15.2.0 release qualification

Maintainer direction, 2026-12-10: stabilize, consolidate, qualify, then prepare a release. No new features or HBFS v5 implementation. Do not publish until the maintainer approves.

## Starting state

Work only in `/Users/daddy/Mellivora-HBFS-v4`, branch `release/qualification-15.2.0`. Its starting commit is `c90a8e3`; it includes current LLC main `8b0e07d` and PR #8 head `4a222bf`. `release-upstream` is the authoritative LLC remote. The pre-existing `origin` points to the legacy personal repository: do not push there. The original HBFS branch and other worktrees are preserved. The local ref `review/live-iso-source` pins `6a859b4`, the qualified Live ISO integration source. History was unshallowed and common ancestor `48e96df` verified. No merge has been performed yet.

- Main CI run 48235692593: Sett crash test, block 197 (/sett.bin) referenced but unallocated, free-count mismatch. One of eight crash points failed. Treat as a data-integrity defect.
- PR #8 CI run 48569190475: `FAULT_FAIL write after clear failed` in `fault_inject_test`. PR must not be merged independently before repaired integrated gates pass.
- Local v4 qualification record documents phases 01-04, including corrected journal record layout, scan-before-undo recovery, correct v3 version and cache invalidation. Phases 05-06 not completed. Read `docs/engineering-prompts/HBFS-V4-QUALIFICATION.md` and `HBFS-V4-15.2.0.md`. The older kickoff targets a different branch: use this release plan instead.
- Fresh host checks on c90a8e3: format selection 3, journal 11, checksums 29, extents 15 passed. Broken V5 handoff link found and repaired during setup; rerun docs gate.
- Earlier ISO `6a859b4` passed automated live/install/EHCI/capacity gates with manifest dated Dec 2. This does not qualify the merged code. UTM human matrix not completed.

## Execution order

1. `01-consolidate.md`: integrate the pinned local Live ISO work; preserve both filesystem and installer fixes. Resolve the four known conflicts deliberately.
2. `02-filesystem.md`: validate v3/v4 durability and every failure mode; repair root causes; prove compatibility.
3. `03-system-regression.md`: run strict gates including runtime, memory, SSH, Burrows and application/shell regression.
4. `04-installer.md`: build and test the exact Live ISO and installer artifacts against disposable guests; record human UTM checks separately.
5. `05-release-package.md`: documentation, version, final clean-build gates, packages/checksums and a release recommendation. Never publish without explicit approval.

## Working rules

Read AGENTS.md, HBSS.md, existing engineering evidence, and applicable tests before edits. Inspect actual source rather than trusting historical documentation. Execute tasks, not just summarize them. Keep focused local commits and an evidence ledger in `QUALIFICATION.md`. Record exact commands, commit, tool versions, exit codes, logs and unresolved risks. Do not change tests merely to pass. Never reinterpret failure, skipped checks, missing dependencies or an untested configuration as success. Use disposable images, no physical drives or user disks, no unrelated VMs/processes, no credentials in logs, no destructive conversion. Run resource-intensive gates sequentially, use bounded timeouts and inspect free space. If a gate is blocked, record why, pursue independent non-destructive checks, and keep release on HOLD. No remote pushes, merging remote PRs, tags, release uploads or changes to current published release without maintainer approval. Local integration merge on this dedicated branch is authorized. Do not modify other worktrees. Default filesystem and final version changes must follow the actual acceptance gates. Feature freeze includes v5 and browser feature additions.

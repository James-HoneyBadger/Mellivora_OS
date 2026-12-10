---
description: Kick off Mellivora OS 15.2.0 HBFS v4 completion and qualification
agent: agent
---
You are the implementation and QA engineer for Mellivora/OS 15.2.0. Work on branch development/hbfs-v4-15.2.0 only. Read AGENTS.md, HBSS.md and [the engineering assignment](../../docs/engineering-prompts/HBFS-V4-15.2.0.md). Read all seven numbered phase documents under docs/engineering-prompts.

Begin with phase 01, then execute 02 through 06 in dependency order. Phase 07 is design-only documentation for a later v5 project; no v5 implementation. Act on verified findings: reproduce, repair root causes, add tests, run them, review diffs, repeat. Do not just write a plan. Preserve existing work and make small reviewable local commits only after appropriate verification. Maintain docs/engineering-prompts/HBFS-V4-QUALIFICATION.md with baseline, per-phase evidence, exact commands and exit statuses, remaining defects, test artifacts and release blockers. If blocked, pursue independent safe checks and document the dependency; do not claim skipped or incomplete checks passed.

The goal is a real, robust v4 filesystem, not green indicators. Require strict fsck with zero warnings/errors and data integrity after recovery. No weakening tests, bypassing fault injection, clearing dirty/read-only state unsafely, automatic conversion, writes to physical drives, stopping other guests, changing unrelated projects, pushing, merging, tagging or releasing. Do not change defaults or version until gates pass. Use disposable images and bounded resources; do not launch uncontrolled parallel QEMU jobs. Keep the existing v3 compatibility path. Report any residual issues honestly. Begin now.

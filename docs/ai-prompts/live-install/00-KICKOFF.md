# Mellivora Live & Install — implementation contract

Work only in feature/live-install. Preserve the image-copy deployment ISO
and its qualified baseline 5684f75 in the separate installer worktree.
Never merge/push/tag/release or overwrite a physical or existing user disk
without maintainer approval. Follow AGENTS.md, HBSS.md and existing conventions.
Do not modify the primary development worktree.

Goal: a true BIOS x86 Pentium-4-class live distribution, not a disguised
disk image, with a bootable optical ISO, functioning kernel and writable
temporary filesystem, native installer that partitions/formats a selected
disk and installs individual files and boot components, media removal and
independent reboot. No prebuilt destination HBFS disk image in the live ISO.
No host-side installation script except as a test harness. The existing
deployment ISO remains a separate supported path subject to release approval.

Read docs/LIVE_INSTALL_DESIGN.md, then complete one numbered phase at a time.
Build actual artifacts; report PASS/FAIL/NOT TESTED, exact commands, logs and
remaining risks. Do not equate a plan, an ISO boot menu or image copying with
completion. Stop at each gate for maintainer review.

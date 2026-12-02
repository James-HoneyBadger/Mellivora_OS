# Mellivora remote access and native SSH — master kickoff

Act as lead systems and security engineer for Honey Badger Universe LLC. Work on the x86 Mellivora OS repository at /Users/daddy/Mellivora_OS (not the PicoCalc firmware). Read AGENTS.md, HBSS.md, SECURITY.md and all six numbered prompts in this directory first.

Goal: prove host-to-guest remote command execution using existing facilities, then evaluate and, only if feasible and adequately secured, implement native SSH-2 interoperability with standard OpenSSH. A genuine working serial or native-protocol client is valuable even if SSH is deferred.

Execute phases 01–06 sequentially. Establish baseline before changing code, preserve dirty working tree and running QEMU instance, isolate development in a separate branch/worktree and disposable disk images. Do not bypass disk locks. Keep experimental listeners local-only, default disabled, no default credentials, and no unrestricted SYSTEM exposure. Never roll your own cryptography. Require secure entropy and verified host keys. Do not loosen system security, buy tools, restart live VMs, flash hardware, merge main, push or publish without explicit approval.

Advance autonomously only when each phase's evidence and security gates pass. If blocked, record the blocker and deliver completed safe milestones; do not claim untested support. Keep scope small enough for solo FOSS maintenance. Maintain REMOTE_ACCESS_PROGRESS.md with phase, baseline, decisions, changes, reproducible commands, sanitized test evidence, resource measurements, limitations and next steps. Use logical local commits in the isolated branch only. Distinguish serial, native protocol, host SSH bridge and native guest SSH in all documentation.

Begin Phase 01 now.

# Mellivora/OS 17 — Core architecture refactor

Status: independent local architecture development, not a release candidate. The 16.0.1 tag and ongoing 16.5 development are not modified. The branch is initially based on the verified 16.0.1 commit for reproducible comparisons; incorporate separately qualified 16.5 changes before final 17 integration. Version strings remain historical during the equivalence stage.

## Objectives

* A small boot/composition layer, coherent subsystem directories, explicit dependencies, narrow documented entry points, and ownership of state by the subsystem that uses it.
* Separate platform (x86 boot, CPU, ACPI, interrupt controllers, timer, drivers) from policy (scheduler, object/session/service management) and services (VFS/HBFS, network, console, IPC). Stable kernel-to-user syscall ABI and file formats until separately versioned migrations are approved.
* Replace miscellaneous catch-all files and direct cross-subsystem global access with interfaces. Separate syscall validation/translation from implementations. Prefer ordinary C for maintainable platform-independent logic where the existing freestanding ABI permits it; retain assembly where hardware and ABI require it.
* Move shell/command policy toward user space where safe; no sudden rewrite, hidden compatibility changes, or mass removal. Preserve standalone programs, HBFS v3/v4, native runtime, 16.5 utility and Prism compatibility.
* Single source of truth for ABI constants; explicit build dependency tracking and focused subsystem tests. Keep strict regression gates, safety checks and recovery behavior.

## Sequence

1. Establish reproducible baseline, dependency inventory and module ownership. Extract mechanically ordered modules without changing bytes; compare kernel image, boot and test results on Acer.
2. Partition shell, syscall and utility monoliths by responsibility. Audit each exported symbol, global state, call context, locks, ownership and cross-subsystem edges before changing behavior.
3. Introduce interfaces around storage, device access, scheduler/object lifetimes, VMM, process I/O, and platform services. Move state behind these interfaces in small, independently testable steps; do not pretend a new filename is encapsulation.
4. Migrate suitable pure logic to separately compiled C, preserving calling conventions and kernel/user isolation; add unit, malformed input and fault-injection tests and verify performance.
5. Integrate qualified 16.5 functionality, run full strict Acer qualification, all media checks and compatibility tests. Only then assign final 17 version metadata or discuss publication.

## First change

Split the historical utility umbrella into 13 ordered sibling includes. Raw concatenated source is byte-identical, and Make's existing kernel/*.inc dependencies cover the new files. Binary equivalence and guest tests are required before this stage is accepted. It is an initial mechanical decomposition, not the completed refactor.

## Capstone release direction (owner clarification)

17 is intended to be the definitive culmination of Mellivora/OS, not a cosmetic version bump. Complete and retain the useful 16.5 capabilities, then make the internal architecture understandable, maintainable and cohesive. The core must have real ownership, contracts and testable boundaries, not merely reorganized files. Favor consolidation and reduction of accidental complexity over feature-count growth. No arbitrary removal of working capabilities; preserve the original CLI-first identity, lightweight Prism, native development and independent workstation direction. Prioritize robust behavior, documentation and diagnostics over release timing.

## Syscall decomposition

Keep pointer checks, errno and the positional dispatch table in the existing central include so ABI validators still see the actual table. Extract eight ordered implementation groups, preserving the source bytes and all dispatch indices. These are transitional ownership groups, not yet isolated services; terminal constants and nearby explanatory comments may remain in the preceding group until the boundary contracts are reviewed. Next: dependency inventory, explicit APIs, relocation of validation, and state ownership.

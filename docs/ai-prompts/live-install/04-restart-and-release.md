# Phase 04 — restart and qualification

Provide actual restart action after explicit media-removal prompt; bounded
fallback if reset hardware unavailable. Test boot from installed disk with
empty optical drive still configured, no special drive reorder. QEMU tests
must boot ISO alone, run live commands, install via guest UI onto blank disk,
verify file manifest and fsck, remove media, boot without ISO, run same
commands and persist a file across restart. Add UTM manual acceptance matrix
with ordinary PC IDE configuration and exact documented requirements.
Independent emulator and physical PC status separately NOT TESTED until
observed. Produce checksum, reproducible build, docs, release candidate.
Retain old deployment ISO and its distinct name. Never publish before
maintainer review.

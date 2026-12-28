# Mellivora 17 core checkpoint — 2026-12-28

Source-only reconstruction of the Acer vfstat-reviewed candidate, based on v16.0.1; not a release. Generated artifacts excluded.

- VFS/fstat guest probe passed (CORE_VFSTAT_OK).
- Earlier open-flags A/B performance and footprint test passed.
- Strict syscall qualification previously failed (exit 2); remains a blocker.
- Descriptor and truncation-safety work is ongoing.

Rebuild and rerun strict qualification against this Git checkpoint before integration. Stable v16.0.1 is unchanged.

Imported source whitespace normalized; no intended behavioral change.

Qualification follow-up: restore the original candidate composition-test helper omitted from source reconstruction. No kernel or runtime source changes.

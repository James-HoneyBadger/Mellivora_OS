# Interactive QA repair scope (2026-12-11)

Base: 45678b5. No release or main-branch changes. Burrows is experimental and not a release gate.

Observed passes: PS/2 QEMU console, IDE install, independent disk boot, file creation, copy/move/delete, error handling, warm reboot persistence. Cold boot not explicitly confirmed. UTM USB input fails after BIOS menu. UTM was configured with i8042 off, UHCI input devices (tablet, mouse, keyboard) and additional xHCI; a PS/2 controller override did not restore input. Single-keyboard EHCI coverage is insufficient. USB enumeration currently retains only one device and first connected port. Reproduce exact topology with i8042 off and keyboard last; implement safe per-port enumeration and class selection, preserving existing mass-storage behavior. Add xHCI as a separately scoped driver only if necessary. Test keyboard-only, mixed input, storage, disconnect/reconnect and unsupported controller diagnostics.

Shell: left arrow erased visible text; line editor also terminated at cursor rather than end. Repair cursor movement separately from deletion; verify full-line execution with cursor in the middle, insertion, backspace/delete and wrap. Test repeat delay/rate empirically on PS/2 and USB before adjusting hardware typematic or adding software repeat. Avoid duplicate repeat sources.

Install: serial log confirmed INSTALL_VERIFIED and subsequent disk-only boot. CD-first QEMU relaunched live after restart; existing wizard instructs eject/shutdown but workflow is confusing. Verify boot-menu hard-disk option and safe restart/shutdown; test with CD still attached, with empty optical drive, and with no optical device. Never silently overwrite a disk.

Live archive: one warm restart logged LIVE: archive is corrupt or truncated and LIVE: root setup failed, then misleading success log and shell. Another boot succeeded. Reproduce repeated warm boots of identical ISO, hash exact artifact, instrument loader archive address/length and CRC, identify overlap or incomplete read; do not suppress validation. Fail closed before installer or normal shell on failed root setup; add corrupted archive regression and verify installed disk remains untouched.

Release HOLD pending repairs and targeted regression, then repeat interactive QA. No physical disk or unrelated VM changes.

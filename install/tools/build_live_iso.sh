#!/usr/bin/env bash
#
# build_live_iso.sh - build the Mellivora OS live ISO
#
# The live disc boots the real kernel from the CD with no hard disk: its El
# Torito boot image is install/boot/stage1.asm (unchanged) plus a live loader
# (install/boot/liveboot.asm) that reads /KERNEL.BIN and /LIVE.ARC from the
# ISO9660 tree, loads the kernel to 0x100000, reserves a RAM root window in
# the E820 map, and enters protected mode. The kernel formats the RAM root and
# populates it file by file from the archive - no destination disk image.
#
# Usage: build_live_iso.sh [KERNEL] [ARCHIVE] [OUTPUT]
#
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"

KERNEL="$ROOT/kernel.bin"
ARCHIVE="$ROOT/live.arc"
OUTPUT="$ROOT/mellivora-live.iso"
VERIFY=1

info() { echo ":: $*"; }
ok()   { echo " ✓ $*"; }
die()  { echo " ✗ $*" >&2; exit 1; }

while [[ $# -gt 0 ]]; do
  case "$1" in
    -h|--help) sed -n '2,14p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    --kernel) KERNEL="$2"; shift 2 ;;
    --archive) ARCHIVE="$2"; shift 2 ;;
    --out) OUTPUT="$2"; shift 2 ;;
    --no-verify) VERIFY=0; shift ;;
    *) die "unknown option: $1" ;;
  esac
done

command -v nasm >/dev/null 2>&1 || die "nasm not found"
command -v xorriso >/dev/null 2>&1 || die "xorriso not found"

[[ -f "$KERNEL" ]] || die "kernel not found: $KERNEL (run 'make kernel-only')"
[[ -f "$ARCHIVE" ]] || die "live archive not found: $ARCHIVE (run tools/build_live_archive.py)"

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

info "Assembling the El Torito boot image"
nasm -f bin -o "$WORK/stage1.bin" "$ROOT/install/boot/stage1.asm"
nasm -f bin -o "$WORK/liveboot.bin" "$ROOT/install/boot/liveboot.asm"
STAGE1_BYTES=$(wc -c < "$WORK/stage1.bin")
PAYLOAD_BYTES=$(wc -c < "$WORK/liveboot.bin")
[[ "$STAGE1_BYTES" -le 2048 ]] || die "stage1 is $STAGE1_BYTES bytes"
[[ "$PAYLOAD_BYTES" -le $((64 * 1024)) ]] || die "liveboot is $PAYLOAD_BYTES bytes"

mkdir -p "$WORK/tree/boot"
truncate -s $((64 * 1024)) "$WORK/liveboot.bin"
cat "$WORK/stage1.bin" "$WORK/liveboot.bin" > "$WORK/tree/boot/liveboot.bin"
ok "boot image: ${STAGE1_BYTES} byte stub + ${PAYLOAD_BYTES} byte live loader"

info "Staging the ISO tree"
cp "$KERNEL" "$WORK/tree/KERNEL.BIN"
cp "$ARCHIVE" "$WORK/tree/LIVE.ARC"
cp "$ROOT/README.md" "$ROOT/LICENSE" "$WORK/tree/" 2>/dev/null || true
if [[ -d "$ROOT/docs" ]]; then
  mkdir -p "$WORK/tree/docs"
  cp "$ROOT/docs"/*.md "$WORK/tree/docs/" 2>/dev/null || true
fi

# Build beside the output and move it into place only after it verifies. The
# old recipe deleted $OUTPUT first, so a build that failed half-way left no
# disc where a qualified one used to be, and a build that failed after writing
# replaced qualified bytes with an unverified image.
STAGE="$OUTPUT.tmp-$$"
trap 'rm -rf "$WORK"; rm -f "$STAGE"' EXIT

info "Building $STAGE"
xorriso -as mkisofs \
  -R -J -iso-level 3 \
  -V MELLIVORA_LIVE \
  -A "Mellivora OS live" \
  -b boot/liveboot.bin -no-emul-boot -boot-load-size 4 \
  -o "$STAGE" "$WORK/tree" >/dev/null 2>&1

[[ -f "$STAGE" ]] || die "xorriso did not produce $STAGE"

if [[ "$VERIFY" -eq 1 ]]; then
  info "Verifying the ISO"
  TORITO=$(xorriso -indev "$STAGE" -report_el_torito plain 2>&1)
  grep -q "El Torito" <<<"$TORITO" || die "no El Torito boot record"
  LISTING=$(xorriso -indev "$STAGE" -find / 2>&1)
  grep -q "/KERNEL.BIN" <<<"$LISTING" || die "KERNEL.BIN missing"
  grep -q "/LIVE.ARC" <<<"$LISTING" || die "LIVE.ARC missing"
  ok "El Torito record, kernel and archive verified"
fi

mv -f "$STAGE" "$OUTPUT"
ISO_BYTES=$(wc -c < "$OUTPUT")
echo
ok "live ISO ready: $OUTPUT"
info "size:   $(numfmt --to=iec-i --suffix=B "$ISO_BYTES")"
info "sha256: $(sha256sum "$OUTPUT" | cut -d' ' -f1)"

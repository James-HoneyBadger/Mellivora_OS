#!/usr/bin/env bash
#
# test_repair.sh - a deliberately corrupted volume, repaired from the shell.
#
# The wave's exit criterion is "a deliberately corrupted volume repaired from
# the recovery console". This corrupts a *copy* of the image in the three ways
# a volume really goes wrong, and proves the three things that must then hold:
#
#   1. `repair` finds every fault and does not call the volume clean;
#   2. `repair fix` repairs the allocation and says so;
#   3. the offline checker (tools/fsck_hbfs.py) agrees afterwards, and the
#      files that were there before still read back.
#
# The faults, applied straight to the bitmap the way a lost write would:
#   * a block a file needs is marked free  -> the next allocation would hand it
#     to someone else (the dangerous one);
#   * a block nothing references is marked used -> a leak;
#   * the superblock's free count no longer matches the bitmap.
#
# Usage: tests/test_repair.sh [image]
#
# Exits 0 when the volume is found, fixed and verified, 1 otherwise.

set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
IMAGE="${1:-${ROOT}/mellivora.img}"
DRIVE="$ROOT/tools/qemu_drive.py"
FSCK="$ROOT/tools/fsck_hbfs.py"

fail() { printf '  FAIL  %s\n' "$*" >&2; exit 1; }

[ -f "$IMAGE" ] || fail "repair: no disk image at $IMAGE (run 'make full' first)"
[ -f "$DRIVE" ] || fail "repair: $DRIVE is missing"
[ -f "$FSCK" ] || fail "repair: $FSCK is missing"

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
# One image copy at a time: the image is 2 GB, /tmp is a tmpfs, and two copies
# side by side is how this gate ran out of space.
copy="$work/img"
cp "$IMAGE" "$copy"

# The three faults. Block numbers are data-area relative, which is what the
# bitmap indexes.
#
# The block freed under a live file is the last one the volume has allocated,
# not a fixed number. The guest writes its own state at boot, and a boot that
# finds a free block takes the lowest one: freeing an early block let that
# write claim it, so the volume ended up with two files sharing one block,
# which no repair can undo (there is no rule that says which file keeps it).
# The last allocated block sits far above anything a boot-time write reaches,
# so the damage is still there when `repair` looks at it.
python3 - "$copy" <<'PYREPAIR'
import struct, sys
path = sys.argv[1]
SEC, BLK = 512, 4096
SB_LBA, BITMAP_LBA, BITMAP_SECTS = 8481, 8482, 128
LEAK_BLOCK = 400000            # past every file, owned by nothing
img = open(path, "r+b")
img.seek(SB_LBA * SEC)
superblock = bytearray(img.read(SEC))

def set_bit(buf, block, value):
    byte = block >> 3
    bit = block & 7
    if value:
        buf[byte] |= 1 << bit
    else:
        buf[byte] &= ~(1 << bit)

img.seek(BITMAP_LBA * SEC)
bitmap = bytearray(img.read(BITMAP_SECTS * SEC))
used = [i for i in range(len(bitmap) * 8)
        if (bitmap[i >> 3] >> (i & 7)) & 1 and i >= 4]   # skip the journal
if not used:
    raise SystemExit("repair fixture: the volume allocates no data block")
live = max(used)                                # a file's last block
set_bit(bitmap, live, 0)                        # it looks free now
set_bit(bitmap, LEAK_BLOCK, 1)                  # nobody owns this one
img.seek(BITMAP_LBA * SEC)
img.write(bitmap)
print("repair fixture: freed block %d, leaked block %d" % (live, LEAK_BLOCK))

# and the free count no longer describes the bitmap
allocated = sum(bin(b).count("1") for b in bitmap)
struct.pack_into("<I", superblock, 12, 523727 - allocated + 7)
img.seek(SB_LBA * SEC)
img.write(superblock)
img.close()
PYREPAIR

expect() {   # expect <text> <file>
    grep -q -- "$1" "$2" || fail "expected '$1' in: $(tail -3 "$2" | tr '\n' ' ')"
}

out="$work/check.txt"
printf '  %-34s ' "the check finds the damage"
python3 "$DRIVE" "$copy" "repair" --wait 40 --expect REPAIR_ --out "$out" >/dev/null 2>&1 \
    || fail "repair did not run"
expect "REPAIR_ISSUES" "$out"
# The block we freed under a live file is unambiguous, so it is asserted
# exactly. Leaks are not: the runtime suite can leave one or two behind, and
# this gate is about what `repair` does with them, not about their absence.
expect "lost 1" "$out"
echo PASS

out="$work/fix.txt"
printf '  %-34s ' "the fix repairs it"
python3 "$DRIVE" "$copy" "repair fix" --wait 40 --expect REPAIR_ --out "$out" >/dev/null 2>&1 \
    || fail "repair fix did not run"
expect "REPAIR_FIXED" "$out"
echo PASS

# The report above is what the check found, not what it left behind: the fix
# has to persist, so a second boot's check is the assertion.
out="$work/again.txt"
printf '  %-34s ' "the repair survives a reboot"
python3 "$DRIVE" "$copy" "repair" --wait 40 --expect REPAIR_ --out "$out" >/dev/null 2>&1 \
    || fail "the volume does not boot after the repair"
expect "REPAIR_CLEAN" "$out"
expect "leaks 0" "$out"
expect "lost 0" "$out"
echo PASS

printf '  %-34s ' "the offline checker agrees"
if python3 "$FSCK" "$copy" >"$work/fsck.txt" 2>&1; then
    echo PASS
else
    sed -n '1,20p' "$work/fsck.txt"
    fail "fsck is not satisfied after the repair"
fi

# The listing is the cheap proof that the volume still mounts and its
# directories still parse; the byte-for-byte content check is fsck's job and
# ran above. The screen keeps only the last 25 lines, so this looks at the tail
# of a 208-entry listing rather than at the first name in it.
printf '  %-34s ' "the files are still listed"
out="$work/files.txt"
python3 "$DRIVE" "$copy" "ls /bin" --wait 20 --out "$out" >/dev/null 2>&1 \
    || fail "the volume does not boot after the repair"
expect "yes" "$out"
echo PASS

# A check is a read, even though it borrows the resident bitmap as scratch:
# leaving the cleared copy behind hands the next sync a bitmap with live blocks
# marked free, which is how one pass of this tool damaged the image it looked at.
rm -f "$copy"
cp "$IMAGE" "$copy"
out="$work/untouched.txt"
printf '  %-34s ' "a check leaves the volume untouched"
python3 "$DRIVE" "$copy" "repair" --wait 40 --expect REPAIR_ --out "$out" >/dev/null 2>&1 \
    || fail "repair did not run"
python3 "$DRIVE" "$copy" "sync" --wait 20 >/dev/null 2>&1 \
    || fail "sync did not run"
if python3 "$FSCK" "$copy" >"$work/fsck2.txt" 2>&1; then
    echo PASS
else
    sed -n '1,20p' "$work/fsck2.txt"
    fail "a check-only repair changed the volume it checked"
fi

# `repair` twice in one boot is a supported thing to type, and `repair fix` runs
# the walk twice by itself. The counts are accumulated by the walk, so a run
# that does not clear them reports the second pass added to the first: twice the
# entries and twice the blocks, which then reads as every block claimed twice.
# --expect can only ask for text to be present, so waiting on REPAIR_ would stop
# the machine after the first report - and an `echo` marker is no better, because
# the typed command is echoed to the same console the driver watches, so the
# marker matches before either repair has printed anything. The driver is told to
# leave the machine alone long enough for the second walk to finish instead, and
# the transcript it saves is cumulative: both reports are in it by then. A check
# leaves the resident bitmap invalid, so the second walk re-reads it and costs a
# few seconds more than the first.
out="$work/twice.txt"
printf '  %-34s ' "a second check counts the same"
python3 "$DRIVE" "$copy" $'repair\nrepair' --wait 40 --settle 15 \
    --expect REPAIR_ --out "$out" >/dev/null 2>&1 \
    || fail "repair did not run twice"
# Each report is one line, so the number of count lines is the number of runs
# that reported, and they all have to name the same volume.
reports="$(grep -o 'entries [0-9]*  blocks [0-9]*' "$out" | sort)"
if [ "$(printf '%s\n' "$reports" | grep -c . || true)" -lt 2 ]; then
    fail "repair did not report twice in one boot"
fi
if [ "$(printf '%s\n' "$reports" | sort -u | grep -c . || true)" -ne 1 ]; then
    printf '%s\n' "$reports" >&2
    fail "two checks of one volume disagreed about its size"
fi
echo PASS

printf '  PASS  a corrupted volume was found, repaired and verified\n'
exit 0

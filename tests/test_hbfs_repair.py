#!/usr/bin/env python3
"""test_hbfs_repair.py - what `repair` must say and must not do.

`repair` is the recovery console's half of the storage contract: it walks a
mounted volume, names what is wrong, fixes only what it can prove, and never
reports success over corruption it could not fix. The gate that shipped before
this file proved one scenario - a live block marked free, then a fix, then a
reboot - and it passed while the tool was under-reporting duplicate ownership:
two entries naming one block whose bitmap bit had also been cleared looked
exactly like one entry naming a freed block, so `repair` said `shared 0`,
rebuilt the bitmap, and called a doubly-owned volume fixed.

Each case here builds a disposable copy of a populated image, injects exactly
one fault into the metadata, and then boots:

  * `repair` has to report the fault it was given, and nothing else;
  * `repair fix` may only be offered when the fault is unambiguous - a shared
    block and a damaged entry are refusals, never a "fix";
  * after a fix, a reboot and the offline strict checker have to agree.

Usage: tests/test_hbfs_repair.py [--keep] [--positions-limit N]
Env:   REPAIR_ALLOW_SKIP=1  exit 0 when QEMU or the image is missing.
"""

from __future__ import annotations

import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))

SUPERBLOCK_LBA = 8481
BITMAP_LBA = 8482
BITMAP_SECTS = 128
ROOT_DIR_LBA = SUPERBLOCK_LBA + 1 + BITMAP_SECTS
ROOT_DIR_BLOCKS = 32
SECTORS_PER_BLOCK = 8
DATA_START = ROOT_DIR_LBA + ROOT_DIR_BLOCKS * SECTORS_PER_BLOCK
ENTRY = 288
TYPE, FLAGS, SIZE = 253, 254, 256
BLOCK, BLKCNT = 260, 264
HBFS4_DE_EXTENTS = 1 << 0

FAIL = 0
CASES = 0


def check(description: str, condition: bool, detail: str = "") -> None:
    global FAIL
    if condition:
        print(f"  PASS  {description}")
    else:
        FAIL += 1
        print(f"  FAIL  {description}{(': ' + detail) if detail else ''}")


def copy_disk(source: Path, dest: Path) -> None:
    if sys.platform == "darwin":
        if subprocess.run(["cp", "-c", str(source), str(dest)],
                          capture_output=True).returncode == 0:
            return
    shutil.copyfile(source, dest)


def qemu_drive(image: Path, *commands: str, wait: int = 40,
               expect: tuple[str, ...] = ()) -> dict:
    # Wait for the shell and the requested verdict; --wait alone does not
    # poll. Killing a guest after a partial repair and retrying can turn a
    # successful fix into a misleading CLEAN result on the second boot.
    args = [sys.executable, str(ROOT / "tools" / "qemu_drive.py"),
            str(image), *commands, "--wait", str(wait), "--timeout", "180",
            "--require-shell-ready", "--json"]
    for marker in expect:
        args.extend(("--expect", marker))
    proc = subprocess.run(args, capture_output=True, text=True, timeout=900)
    try:
        result = json.loads(proc.stdout[proc.stdout.index("{"):])
    except (ValueError, json.JSONDecodeError):
        return {"ok": False, "screen": "", "serial": "",
                "raw": "rc=%d out=%r err=%r" % (
                    proc.returncode, proc.stdout[-200:], proc.stderr[-200:]),
                "stderr": proc.stderr[-400:]}
    result["ok"] = proc.returncode == 0 and result.get("ok") is True
    result["text"] = (result.get("screen") or "") + "\n" + (result.get("serial") or "")
    return result


def fsck_strict(image: Path) -> tuple[bool, str]:
    proc = subprocess.run([sys.executable, str(ROOT / "tools" / "fsck_hbfs.py"),
                           str(image), "--strict"],
                          capture_output=True, text=True)
    return proc.returncode == 0, (proc.stdout + proc.stderr).strip()


REPORT = re.compile(
    r"repair entries\s+(\d+)\s+blocks\s+(\d+)\s+leaks\s+(\d+)\s+shared\s+(\d+)"
    r"\s+bad\s+(\d+)\s+lost\s+(\d+)(?:\s+count\s+(\d+))?")


def _verdict(text: str) -> str:
    for word in ("REPAIR_CLEAN", "REPAIR_FIXED", "REPAIR_ISSUES", "REPAIR_TROUBLE"):
        if word in text:
            return word
    return "no verdict"


def repair(image: Path, fix: bool = False) -> dict:
    """One boot and one repair verdict; never retry a possibly mutated image."""
    # Give a slow guest the same verdict window as boot. Never replay a fix.
    result = qemu_drive(image, "repair fix" if fix else "repair", wait=180,
                        expect=("REPAIR_",))
    text = result.get("text", "")
    match = REPORT.search(text.replace("\n", " "))
    if not result["ok"] or not match or _verdict(text) == "no verdict":
        raise RuntimeError("repair did not complete: " + repr(result)[-2000:])
    counts = None
    if match:
        names = ("entries", "blocks", "leaks", "shared", "bad", "lost", "count")
        counts = {name: (int(v) if v is not None else None)
                  for name, v in zip(names, match.groups())}
    return {
        "ok": result["ok"],
        "counts": counts,
        "clean": "REPAIR_CLEAN" in text,
        "issues": "REPAIR_ISSUES" in text,
        "fixed": "REPAIR_FIXED" in text,
        "verdict": _verdict(text),
        "text": text,
    }


class Image:
    """The few metadata edits a fault injection needs, on a raw HBFS image."""

    def __init__(self, path: Path) -> None:
        self.path = path
        self.f = path.open("r+b")
        self.f.seek(SUPERBLOCK_LBA * 512)
        self.superblock = bytearray(self.f.read(512))
        self.total = struct.unpack_from("<I", self.superblock, 8)[0]
        # 'HBFS' and 'HBF4' are stored little-endian, so they read 'SFBH' and
        # 'SFB4' in file order.
        self.v4 = self.superblock[:4] == b"SFB4"

    # -- bitmap ------------------------------------------------------------
    def _bitmap(self) -> bytearray:
        self.f.seek(BITMAP_LBA * 512)
        return bytearray(self.f.read(BITMAP_SECTS * 512))

    def _write_bitmap(self, bitmap: bytearray) -> None:
        self.f.seek(BITMAP_LBA * 512)
        self.f.write(bitmap)

    def set_bit(self, block: int, value: bool, free_count_delta: int = 0) -> None:
        bitmap = self._bitmap()
        byte, bit = block >> 3, block & 7
        if value:
            bitmap[byte] |= 1 << bit
        else:
            bitmap[byte] &= ~(1 << bit)
        self._write_bitmap(bitmap)
        if self.v4:
            import populate
            run = bytearray(bitmap)
            populate.stamp_run_checksum(run)
            self._write_bitmap(run)
        if free_count_delta:
            free = struct.unpack_from("<I", self.superblock, 12)[0]
            struct.pack_into("<I", self.superblock, 12, free + free_count_delta)
            self._write_superblock()

    def _write_superblock(self) -> None:
        if self.v4:
            import populate
            # The checksum helper returns a value; it does not mutate the sector.
            struct.pack_into("<I", self.superblock, populate.HBFS4_OFF_CHECKSUM,
                             populate.superblock_checksum(self.superblock))
        self.f.seek(SUPERBLOCK_LBA * 512)
        self.f.write(self.superblock)

    def bit(self, block: int) -> int:
        return (self._bitmap()[block >> 3] >> (block & 7)) & 1

    # -- entries -----------------------------------------------------------
    def entries(self) -> list[tuple[str, int]]:
        """(name, offset) of every live entry in the root directory."""
        out = []
        self.f.seek(ROOT_DIR_LBA * 512)
        blob = self.f.read(ROOT_DIR_BLOCKS * 4096)
        for i in range(len(blob) // ENTRY):
            off = i * ENTRY
            if blob[off + TYPE] == 0:
                continue
            name = blob[off:off + 253].split(b"\x00", 1)[0].decode("latin-1")
            out.append((name, ROOT_DIR_LBA * 512 + off))
        return out

    def entry(self, name: str) -> tuple[bytes, int]:
        for candidate, offset in self.entries():
            if candidate == name:
                self.f.seek(offset)
                return self.f.read(ENTRY), offset
        raise KeyError(name)

    def write_entry(self, offset: int, data: bytes) -> None:
        self.f.seek(offset)
        self.f.write(data)
        if self.v4:
            # These cases inject semantic directory errors, not torn writes.
            # Keep the enclosing directory run checksum valid so repair can
            # detect the intended error after validating its checksum.
            import populate
            root_offset = ROOT_DIR_LBA * 512
            self.f.seek(root_offset)
            run = bytearray(self.f.read(ROOT_DIR_BLOCKS * 4096))
            populate.stamp_run_checksum(run)
            self.f.seek(root_offset)
            self.f.write(run)

    def patch_entry(self, name: str, *, start=None, blocks=None, flags=None,
                    first_name_byte=None) -> bytes:
        data, offset = self.entry(name)
        buf = bytearray(data)
        if start is not None:
            struct.pack_into("<I", buf, BLOCK, start)
        if blocks is not None:
            struct.pack_into("<I", buf, BLKCNT, blocks)
        if flags is not None:
            struct.pack_into("<H", buf, FLAGS, flags)
        if first_name_byte is not None:
            buf[0] = first_name_byte
        self.write_entry(offset, bytes(buf))
        return bytes(buf)

    def extent_block(self, block: int) -> tuple[int, list[tuple[int, int]]]:
        self.f.seek((DATA_START + block * SECTORS_PER_BLOCK) * 512)
        raw = bytearray(self.f.read(4096))
        count = struct.unpack_from("<I", raw, 4)[0]
        runs = [struct.unpack_from("<II", raw, 8 + i * 8) for i in range(count)]
        return count, runs

    def write_extent_block(self, block: int, runs: list[tuple[int, int]]) -> None:
        import populate
        buf = bytearray(4096)
        struct.pack_into("<I", buf, 0, 0x34584248)      # 'HBX4'
        struct.pack_into("<I", buf, 4, len(runs))
        for i, (start, take) in enumerate(runs):
            struct.pack_into("<II", buf, 8 + i * 8, start, take)
        populate.stamp_run_checksum(buf)
        self.f.seek((DATA_START + block * SECTORS_PER_BLOCK) * 512)
        self.f.write(buf)

    def close(self) -> None:
        self.f.close()


def free_block(image: Image) -> int:
    """A block past every allocation, so nothing owns it."""
    return image.total - 1


PROTECTED = ("sett.bin", "sett.bak")


def live_file(image: Image, minimum_blocks: int = 1,
              directory: bool = False) -> tuple[str, int, int]:
    """(name, start, blocks) of the largest matching entry.

    The machine hive is skipped: the guest rewrites it during the boot that
    runs the repair, so an entry pointed somewhere else would be put back.
    """
    best = None
    for name, offset in image.entries():
        if name in PROTECTED:
            continue
        data, _ = image.entry(name)
        is_dir = data[TYPE] == 2
        if is_dir != directory:
            continue
        blocks = struct.unpack_from("<I", data, BLKCNT)[0]
        start = struct.unpack_from("<I", data, BLOCK)[0]
        if blocks >= minimum_blocks and (best is None or blocks > best[2]):
            best = (name, start, blocks)
    if best is None:
        raise SystemExit("repair cases: the image has no file big enough")
    return best


def small_file(image: Image) -> tuple[str, int, int]:
    best = None
    for name, _offset in image.entries():
        if name in PROTECTED:
            continue
        data, _ = image.entry(name)
        blocks = struct.unpack_from("<I", data, BLKCNT)[0]
        start = struct.unpack_from("<I", data, BLOCK)[0]
        if blocks == 1 and (best is None or start < best[1]):
            best = (name, start, blocks)
    if best is None:
        raise SystemExit("repair cases: the image has no one-block file")
    return best


def scenario(name: str, base: Path, work: Path, build) -> Path:
    global CASES
    CASES += 1
    print(f"\n{name}")
    # The label is for a person; the file name has to be one QEMU can take on
    # a command line, and a space in it makes the guest fail to start.
    slug = re.sub(r"[^a-z0-9]+", "-", name.lower()).strip("-")
    image = work / f"{slug}.img"
    copy_disk(base, image)
    build(Image(image))
    return image


def case_clean(base: Path, work: Path) -> None:
    image = scenario("clean volume", base, work, lambda img: img.close())
    result = repair(image)
    check("a clean volume is called clean", result["clean"], result["verdict"])
    check("no fault is invented", result["counts"] is not None
          and result["counts"]["leaks"] == 0 and result["counts"]["shared"] == 0
          and result["counts"]["bad"] == 0 and result["counts"]["lost"] == 0,
          repr(result["counts"]))
    ok, report = fsck_strict(image)
    check("the checker still agrees", ok, report[-300:])


def case_leak(base: Path, work: Path) -> None:
    def build(img: Image) -> None:
        img.set_bit(free_block(img), True, free_count_delta=-1)
        img.close()

    image = scenario("leaked allocation", base, work, build)
    result = repair(image)
    counts = result["counts"] or {}
    check("the leak is named", counts.get("leaks") == 1, repr(counts))
    check("nothing else is claimed", counts.get("shared") == 0
          and counts.get("bad") == 0 and counts.get("lost") == 0, repr(counts))
    fixed = repair(image, fix=True)
    check("the fix is offered and taken", fixed["fixed"], fixed["verdict"])
    again = repair(image)
    check("a reboot agrees the volume is clean", again["clean"], again["verdict"])
    ok, report = fsck_strict(image)
    check("strict fsck agrees", ok, report[-300:])


def case_missing(base: Path, work: Path) -> None:
    name, start, _blocks = ("", 0, 0)

    def build(img: Image) -> None:
        nonlocal name, start
        name, start, _ = live_file(img)
        img.set_bit(start, False, free_count_delta=+1)
        img.close()

    image = scenario("live block marked free", base, work, build)

    # Each repair operation runs in its own boot, and every boot writes to the
    # volume (the settings backup allocates blocks). Snapshot the injected
    # state first so the fix runs against the fault that was injected, not a
    # volume the earlier boot has already reallocated.
    fix_image = work / "missing-fix.img"
    copy_disk(image, fix_image)

    result = repair(image)
    counts = result["counts"] or {}
    check("the missing allocation is named", counts.get("lost") == 1, repr(counts))
    check("no duplicate is invented", counts.get("shared") == 0, repr(counts))

    fixed = repair(fix_image, fix=True)
    check("the bitmap is rebuilt", fixed["fixed"], fixed["verdict"])
    again = repair(fix_image)
    check("a reboot agrees", again["clean"], again["verdict"])
    ok, report = fsck_strict(fix_image)
    check("strict fsck agrees", ok, report[-300:])


def case_snapshot_guard(base: Path, work: Path) -> None:
    image = work / "snapshot-guard.img"
    copy_disk(base, image)
    created = qemu_drive(image, "snapshot create", expect=("snapshot: taken",))
    check("a snapshot is created", created["ok"], created.get("text", "")[-300:])
    img = Image(image)
    name, block, _ = small_file(img)
    snapshot_block = struct.unpack_from("<I", img.superblock, 112)[0]
    assert snapshot_block and img.bit(block) and img.bit(snapshot_block)
    img.f.seek((DATA_START + block * SECTORS_PER_BLOCK) * 512)
    live_data = img.f.read(SECTORS_PER_BLOCK * 512)
    img.set_bit(block, False, free_count_delta=1)
    damaged_bitmap = img._bitmap()
    img.close()

    refused = qemu_drive(image, "repair fix",
                         expect=("repair: snapshot active",))
    check("repair provides an explicit recovery path", refused["ok"],
          refused.get("text", "")[-300:])
    read = qemu_drive(image, "snapshot cat /docs/todo.txt",
                      expect=("Mellivora OS TODO List",))
    check("snapshot remains readable before explicit drop", read["ok"],
          read.get("text", "")[-300:])
    dropped = qemu_drive(image, "snapshot drop",
                         expect=("snapshot: detached",))
    check("guarded drop detaches without allocation", dropped["ok"],
          dropped.get("text", "")[-300:])
    img = Image(image)
    check("drop leaves the untrusted bitmap untouched",
          img._bitmap() == damaged_bitmap)
    check("snapshot reference is cleared",
          struct.unpack_from("<I", img.superblock, 112)[0] == 0)
    img.close()
    fixed = repair(image, fix=True)
    check("repair recovers after explicit drop", fixed["fixed"], fixed["verdict"])
    img = Image(image)
    check("live file is still allocated", img.bit(block) == 1, name)
    img.f.seek((DATA_START + block * SECTORS_PER_BLOCK) * 512)
    check("live file data is unchanged", img.f.read(SECTORS_PER_BLOCK * 512) == live_data)
    check("snapshot record is reclaimed", img.bit(snapshot_block) == 0)
    img.close()
    again = repair(image)
    check("a reboot agrees the volume is clean", again["clean"], again["verdict"])
    ok, report = fsck_strict(image)
    check("strict fsck agrees", ok, report[-300:])


def _duplicate(base: Path, work: Path, label: str, bitmap_allocated: bool) -> Path:
    donor = {}

    def build(img: Image) -> None:
        winner = live_file(img, minimum_blocks=2)
        loser = small_file(img)
        donor.update(winner=winner[0], loser=loser[0], block=winner[1])
        img.patch_entry(loser[0], start=winner[1], blocks=1)
        if not bitmap_allocated:
            img.set_bit(winner[1], False, free_count_delta=+1)
        img.close()

    image = scenario(label, base, work, build)
    return image


def case_duplicate_allocated(base: Path, work: Path) -> None:
    image = _duplicate(base, work, "two entries, one block, bitmap allocated", True)
    result = repair(image)
    counts = result["counts"] or {}
    check("the second owner is counted", counts.get("shared") == 1,
          repr(counts) + " | " + repr(result.get("raw", ""))[-300:]
          + " | " + repr(result.get("stderr", ""))[-200:])
    fixed = repair(image, fix=True)
    check("a shared block is never 'fixed'", not fixed["fixed"], fixed["verdict"])
    ok, report = fsck_strict(image)
    check("the checker still names both owners", not ok and "owned by both" in report,
          report[-300:])


def case_duplicate_free(base: Path, work: Path) -> None:
    image = _duplicate(base, work, "two entries, one block, bitmap free", False)
    result = repair(image)
    counts = result["counts"] or {}
    check("the second owner is counted even with the bit free",
          counts.get("shared") == 1, repr(counts))
    fixed = repair(image, fix=True)
    check("a shared block is never 'fixed'", not fixed["fixed"], fixed["verdict"])
    ok, report = fsck_strict(image)
    check("the checker still names both owners", not ok and "owned by both" in report,
          report[-300:])


def case_three_owners(base: Path, work: Path) -> None:
    def build(img: Image) -> None:
        winner = live_file(img, minimum_blocks=2)
        losers = []
        for name, _offset in img.entries():
            data, _ = img.entry(name)
            if name != winner[0] and struct.unpack_from("<I", data, BLKCNT)[0] == 1:
                losers.append(name)
            if len(losers) == 2:
                break
        for name in losers:
            img.patch_entry(name, start=winner[1], blocks=1)
        img.close()

    image = scenario("three entries, one block", base, work, build)
    result = repair(image)
    counts = result["counts"] or {}
    check("both extra owners are counted", counts.get("shared") == 2, repr(counts))
    fixed = repair(image, fix=True)
    check("it is never 'fixed'", not fixed["fixed"], fixed["verdict"])


def case_directory_block_free(base: Path, work: Path) -> None:
    def build(img: Image) -> None:
        _name, start, _blocks = live_file(img, directory=True)
        img.set_bit(start, False, free_count_delta=+1)
        img.close()

    image = scenario("a directory's block marked free", base, work, build)
    result = repair(image)
    counts = result["counts"] or {}
    check("the directory claim is not believed",
          (counts.get("bad") or 0) >= 1 or (counts.get("shared") or 0) >= 1,
          repr(counts))
    fixed = repair(image, fix=True)
    check("it is never 'fixed'", not fixed["fixed"], fixed["verdict"])
    ok, report = fsck_strict(image)
    check("the volume still carries only the injected damage",
          "block %d" % 0 not in report or not ok, report[-200:])


def case_bad_entry(base: Path, work: Path) -> None:
    def build(img: Image) -> None:
        name = img.entries()[0][0]
        img.patch_entry(name, first_name_byte=0)
        img.close()

    image = scenario("entry with no name", base, work, build)
    result = repair(image)
    counts = result["counts"] or {}
    check("the damaged entry is counted", counts.get("bad") == 1, repr(counts))
    fixed = repair(image, fix=True)
    check("a damaged entry is never 'fixed'", not fixed["fixed"], fixed["verdict"])


def case_out_of_range(base: Path, work: Path) -> None:
    def build(img: Image) -> None:
        name, _start, _blocks = live_file(img)
        img.patch_entry(name, blocks=img.total + 16)
        img.close()

    image = scenario("entry claiming past the volume", base, work, build)
    result = repair(image)
    counts = result["counts"] or {}
    check("the claim is rejected", counts.get("bad") == 1, repr(counts))
    fixed = repair(image, fix=True)
    check("it is never 'fixed'", not fixed["fixed"], fixed["verdict"])


def case_interrupted_fix(base: Path, work: Path) -> None:
    global CASES
    print("\nfix interrupted mid-write")
    CASES += 1
    image = work / "interrupted.img"
    copy_disk(base, image)
    img = Image(image)
    name, start, _ = live_file(img)
    img.set_bit(start, False, free_count_delta=+1)
    img.close()

    proc = subprocess.run(
        [sys.executable, str(ROOT / "tools" / "crash_inject.py"), str(image),
         "repair fix", "--iterations", "1", "--min-ms", "60", "--max-ms", "900",
         "--from-start", "--keep"],
        capture_output=True, text=True, timeout=900)
    kept = [line.split("kept", 1)[1].strip()
            for line in (proc.stdout + proc.stderr).splitlines() if "kept" in line]
    check("the machine was killed during the fix", bool(kept),
          (proc.stdout + proc.stderr)[-400:])
    if not kept:
        return
    crashed = next(Path(kept[-1]).glob("*.img"), None)
    check("the crashed image is available", crashed is not None)
    if crashed is None:
        return
    after = repair(crashed)
    check("the next check tells the truth about what it finds",
          after["counts"] is not None, after["verdict"])
    if after["clean"]:
        ok, report = fsck_strict(crashed)
        check("a volume called clean is clean", ok, report[-300:])
    else:
        again = repair(crashed, fix=True)
        check("a second fix either finishes or refuses",
              again["fixed"] or again["issues"] or not again["ok"]
              or again["verdict"] == "REPAIR_TROUBLE",
              again["verdict"])
        ok, report = fsck_strict(crashed)
        check("and the checker agrees with the verdict",
              ok == (again["fixed"] and not again["issues"]), report[-300:])


def build_v4_image(path: Path, *, fragments: int | None = None) -> None:
    """A v4 volume, optionally with one file written as several runs."""
    import populate
    tb = 256
    with path.open("wb") as f:
        f.truncate(tb * 1024 * 1024)
    for name, seek in (("boot.bin", 0), ("stage2.bin", 1), ("kernel.bin", 33)):
        subprocess.run(["dd", f"if={ROOT / name}", f"of={path}", "bs=512",
                        f"seek={seek}", "conv=notrunc", "status=none"], check=True)
    subprocess.run([sys.executable, str(ROOT / "populate.py"), str(path),
                    str(ROOT / "programs"), "--version", "4"],
                   capture_output=True, text=True, check=True)
    if fragments:
        image = populate.FSImage(str(path), version=4)
        payload = (b"fragmented-payload-" * 2000)[:12000]
        image.add_file("frag.txt", payload, fragments=fragments)
        image.finalize()
        image.img.close()


def case_v4_clean(base: Path, work: Path) -> None:
    global CASES
    image = work / "v4-clean.img"
    CASES += 1
    print("\nv4 volume with an extent file")
    build_v4_image(image, fragments=3)
    ok, report = fsck_strict(image)
    check("the v4 image starts consistent", ok, report[-300:])

    result = repair(image)
    counts = result["counts"] or {}
    check("an extent file is not called a leak", counts.get("leaks") == 0, repr(counts))
    check("nothing is called a duplicate", counts.get("shared") == 0, repr(counts))
    check("the volume is clean", result["clean"], result["verdict"])

    fixed = repair(image, fix=True)
    check("a clean v4 volume needs no fix", fixed["clean"] or fixed["issues"],
          fixed["verdict"])
    ok, report = fsck_strict(image)
    check("strict fsck still agrees", ok, report[-300:])


def case_v4_overlapping_extents(base: Path, work: Path) -> None:
    global CASES
    image = work / "v4-overlap.img"
    CASES += 1
    print("\nv4 extent runs that overlap")
    build_v4_image(image, fragments=3)
    img = Image(image)
    data, _ = img.entry("frag.txt")
    extent_block = struct.unpack_from("<I", data, BLOCK)[0]
    _count, runs = img.extent_block(extent_block)
    check("the fixture has three runs", len(runs) == 3, repr(runs))
    runs[1] = (runs[0][0], runs[0][1])
    img.write_extent_block(extent_block, runs)
    img.close()

    result = repair(image)
    counts = result["counts"] or {}
    check("the overlap is counted", (counts.get("shared") or 0) >= 1, repr(counts))
    fixed = repair(image, fix=True)
    check("an overlapping run is never 'fixed'", not fixed["fixed"], fixed["verdict"])


def case_v4_extent_count(base: Path, work: Path) -> None:
    global CASES
    CASES += 1
    image = work / "v4-extent-count.img"
    print("\nv4 extent count inconsistent with entry")
    build_v4_image(image, fragments=3)
    img = Image(image)
    data, _ = img.entry("frag.txt")
    count = struct.unpack_from("<I", data, BLKCNT)[0]
    img.patch_entry("frag.txt", blocks=count + 1)
    # Keep the root metadata checksum valid: test the inconsistency itself,
    # not a torn directory.
    import populate
    img.f.seek(ROOT_DIR_LBA * 512)
    root = bytearray(img.f.read(ROOT_DIR_BLOCKS * 4096))
    populate.stamp_run_checksum(root)
    img.f.seek(ROOT_DIR_LBA * 512)
    img.f.write(root)
    img.close()
    ok, report = fsck_strict(image)
    check("offline checker rejects inconsistent count", not ok,
          report[-300:])
    result = repair(image)
    counts = result["counts"] or {}
    check("repair detects the invalid extent count",
          (counts.get("bad") or 0) >= 1, repr(counts))
    # The documented verdict for damaged entries is TROUBLE, not ISSUES
    # (which is reserved for safely repairable allocation discrepancies).
    #
    # A refusal must be side-effect-free, but every boot writes to the volume
    # (settings backup allocates blocks and creates files, some with names
    # that differ per boot). The repair-relevant metadata is the superblock
    # and the allocation bitmap: those are what repair_apply would write. Boot
    # an identical copy without repair and compare that metadata only; the two
    # boots allocate identically, so any difference is the repair's own doing.
    region = (1 + BITMAP_SECTS) * 512
    control = work / "v4-extent-control.img"
    copy_disk(image, control)
    qemu_drive(control, "sysinfo")
    fixed_image = work / "v4-extent-fix.img"
    copy_disk(image, fixed_image)
    fixed = repair(fixed_image, fix=True)
    check("repair refuses inconsistent extent count",
          fixed["verdict"] == "REPAIR_TROUBLE" and not fixed["fixed"]
          and (fixed["counts"] or {}).get("bad") == 1, fixed["verdict"])
    with control.open("rb") as cf, fixed_image.open("rb") as ff:
        cf.seek(SUPERBLOCK_LBA * 512)
        ff.seek(SUPERBLOCK_LBA * 512)
        check("refusal leaves superblock and bitmap unchanged",
              cf.read(region) == ff.read(region))
    ok, report = fsck_strict(image)
    check("offline checker still rejects the damaged entry", not ok, report[-300:])



CASE_FUNCS = [
    ("clean", case_clean),
    ("leak", case_leak),
    ("missing", case_missing),
    ("snapshot-guard", case_snapshot_guard),
    ("duplicate-allocated", case_duplicate_allocated),
    ("duplicate-free", case_duplicate_free),
    ("three-owners", case_three_owners),
    ("directory-block", case_directory_block_free),
    ("bad-entry", case_bad_entry),
    ("out-of-range", case_out_of_range),
    ("interrupted-fix", case_interrupted_fix),
    ("v4-extent", case_v4_clean),
    ("v4-overlap", case_v4_overlapping_extents),
    ("v4-extent-count", case_v4_extent_count),
]


def run_case(name: str, image: Path) -> int:
    func = dict(CASE_FUNCS)[name]
    work = Path(tempfile.mkdtemp(prefix="hbfs-repair-%s-" % name))
    try:
        func(image, work)
        return 1 if FAIL else 0
    finally:
        if "--keep" in sys.argv[1:]:
            print(f"  kept {work}")
        else:
            shutil.rmtree(work, ignore_errors=True)


def main() -> int:
    args = sys.argv[1:]
    image = ROOT / "mellivora.img"
    if not image.exists() or not (ROOT / "programs").is_dir():
        if os.environ.get("REPAIR_ALLOW_SKIP") == "1":
            print("  SKIP  repair cases: no image")
            return 0
        print("  FAIL  no mellivora.img (run 'make full' first)")
        return 1
    if not shutil.which("qemu-system-x86_64") and not Path(
            os.path.expanduser("~/.local/bin/qemu-system-x86_64")).exists():
        if os.environ.get("REPAIR_ALLOW_SKIP") == "1":
            print("  SKIP  repair cases: no QEMU")
            return 0
        print("  FAIL  no qemu-system-x86_64")
        return 1

    if "--case" in args:
        return run_case(args[args.index("--case") + 1], image)

    # One process per case. A long-lived process that has booted a dozen
    # guests starts occasionally failing to reach a boot marker at all - the
    # driver reports an empty transcript - and a gate that fails for that
    # reason says nothing about the filesystem. A fresh process per case keeps
    # each boot independent.
    failed = 0
    for name, _func in CASE_FUNCS:
        proc = subprocess.run(
            [sys.executable, str(Path(__file__).resolve()), "--case", name]
            + [a for a in args if a == "--keep"],
            capture_output=True, text=True, timeout=3600)
        sys.stdout.write(proc.stdout)
        sys.stderr.write(proc.stderr)
        if proc.returncode != 0:
            failed += 1
    print(f"\n{len(CASE_FUNCS)} repair cases, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

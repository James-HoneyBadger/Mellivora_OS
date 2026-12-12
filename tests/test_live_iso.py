#!/usr/bin/env python3
"""Prove the live ISO publication rules without booting anything.

The QEMU gates in tests/test_live.py and friends prove the disc; they are slow
and need a hypervisor. This file proves the rules that decide *whether* a disc
reaches the published path, which is where a lifecycle bug would silently ship
the wrong bytes:

  1. the source fingerprint follows content changes and deletion, so a
     renamed or removed source cannot leave the published image "up to date";
  2. the publication lock refuses a second holder instead of racing it;
  3. a missing gate file is refused before anything is built;
  4. an orphaned programs/*.bin (source deleted, binary left behind) is named;
  5. a failed build or a failed gate leaves the published image and manifest
     byte-for-byte untouched;
  6. a successful run replaces the image atomically, writes a manifest whose
     recorded hash matches the published bytes, and retains the previous
     generation while pruning older ones.

The build and gate steps are injected, so the test runs in about a second and
never touches a disk image. Nothing here claims the disc itself booted.

Usage:
    tests/test_live_iso.py
"""

from __future__ import annotations

import contextlib
import hashlib
import json
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import live_iso as li  # noqa: E402

FAILED = 0


def check(name: str, ok: bool, detail: str = "") -> None:
    global FAILED
    if ok:
        print(f"  PASS  {name}")
    else:
        FAILED += 1
        print(f"  FAIL  {name}{(': ' + detail) if detail else ''}")


@contextlib.contextmanager
def patched(**values):
    saved = {name: getattr(li, name) for name in values}
    for name, value in values.items():
        setattr(li, name, value)
    try:
        yield
    finally:
        for name, value in saved.items():
            setattr(li, name, value)


def layout(tmp: Path) -> dict:
    """Point every published/staged path at a temporary directory."""
    state = tmp / ".build" / "live-iso"
    return dict(
        ROOT=tmp,
        STATE=state,
        CANDIDATES=state / "candidates",
        GENERATIONS=state / "generations",
        LOGS=state / "logs",
        LOCK_PATH=state / "publish.lock",
        PUBLISHED_ISO=tmp / "mellivora-live.iso",
        PUBLISHED_SUM=tmp / "mellivora-live.iso.sha256",
        PUBLISHED_MANIFEST=tmp / "mellivora-live.manifest.json",
    )


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def make_repo(tmp: Path) -> None:
    tmp.mkdir(parents=True, exist_ok=True)
    subprocess.run(["git", "init", "-q"], cwd=tmp, check=True)
    subprocess.run(["git", "config", "user.email", "t@example.invalid"], cwd=tmp, check=True)
    subprocess.run(["git", "config", "user.name", "t"], cwd=tmp, check=True)
    (tmp / "kernel").mkdir()
    (tmp / "kernel" / "boot.inc").write_text("; boot\n", encoding="utf-8")
    (tmp / "Makefile").write_text("live:\n\t@true\n", encoding="utf-8")
    subprocess.run(["git", "add", "-A"], cwd=tmp, check=True)
    subprocess.run(["git", "commit", "-qm", "base"], cwd=tmp, check=True)


def test_fingerprint_tracks_content_and_deletion() -> None:
    print("source fingerprint")
    with tempfile.TemporaryDirectory() as tmpname:
        tmp = Path(tmpname)
        make_repo(tmp)
        with patched(**layout(tmp)):
            first = li.source_fingerprint()
            same = li.source_fingerprint()
            check("is stable when nothing changes", first["fingerprint"] == same["fingerprint"])

            (tmp / "kernel" / "boot.inc").write_text("; boot v2\n", encoding="utf-8")
            changed = li.source_fingerprint()
            check("changes when a tracked file changes", changed["fingerprint"] != first["fingerprint"])

            new = tmp / "kernel" / "added.inc"
            new.write_text("; new\n", encoding="utf-8")
            added = li.source_fingerprint()
            check("changes when an untracked source appears", added["fingerprint"] != changed["fingerprint"])

            new.unlink()
            removed = li.source_fingerprint()
            check("changes when a source is deleted (rename/delete is not invisible)",
                  removed["fingerprint"] == changed["fingerprint"] != added["fingerprint"])


def test_lock_is_exclusive() -> None:
    print("publication lock")
    with tempfile.TemporaryDirectory() as tmpname:
        with patched(**layout(Path(tmpname))):
            with li.PublishLock():
                try:
                    with li.PublishLock():
                        check("a second holder is refused", False, "second lock was granted")
                except li.LifecycleError as exc:
                    check("a second holder is refused", exc.code == li.EXIT_LOCKED,
                          f"exit {exc.code}")
            check("no holder is reported once the lock is released", li.lock_is_held() is False)
            with li.PublishLock():
                check("a live holder is reported", li.lock_is_held() is True)


def test_missing_gate_and_orphans() -> None:
    print("preflight")
    with tempfile.TemporaryDirectory() as tmpname:
        tmp = Path(tmpname)
        layout_kw = layout(tmp)
        gates = dict(li.GATES)
        missing = tmp / "tests"
        missing.mkdir()
        (missing / "test_live.py").write_text("", encoding="utf-8")
        only_live = {"live": gates["live"]}
        with patched(**layout_kw, GATES=only_live):
            try:
                li.assert_gates_present(True)
                check("a missing capacity gate is refused", False, "no error")
            except li.LifecycleError as exc:
                check("a missing gate is refused before building",
                      exc.code == li.EXIT_GATE and "capacity" in str(exc), str(exc))

        (tmp / "programs").mkdir()
        (tmp / "programs" / "stale.bin").write_bytes(b"x")
        with patched(**layout_kw, expected_programs=lambda: {"programs/kept.bin"}):
            orphans = li.orphan_programs()
            check("an orphaned program binary is named",
                  orphans == ["programs/stale.bin"], repr(orphans))


def _publish_fixture(tmp: Path, monkeypatch: dict) -> dict:
    """A publish() with build/gates injected; returns the patched namespace."""
    (tmp / "tests").mkdir(parents=True, exist_ok=True)
    for name in ("test_live.py", "test_install.py", "test_ehci_keyboard.py", "test_capacity.py"):
        (tmp / "tests" / name).write_text("", encoding="utf-8")
    return dict(
        require_tools=lambda with_qemu: None,
        assert_live_iso_overridable=lambda: None,
        orphan_programs=lambda: [],
        toolchain_report=lambda: {"nasm": "test"},
        find_qemu=lambda: None,
        source_fingerprint=lambda: {
            "fingerprint": "f" * 64, "algorithm": "test", "files": 1,
            "commit": "0" * 40, "branch": "test", "dirty": False, "dirty_files": [],
        },
        **monkeypatch,
    )


def test_failure_leaves_published_image_untouched() -> None:
    print("failure leaves the published image alone")
    with tempfile.TemporaryDirectory() as tmpname:
        tmp = Path(tmpname)
        kw = layout(tmp)
        kw["PUBLISHED_ISO"].write_bytes(b"known-good")
        kw["PUBLISHED_MANIFEST"].write_text('{"generation": "old"}\n', encoding="utf-8")
        before = sha(kw["PUBLISHED_ISO"])

        def broken_build(*, clean: bool):
            raise li.LifecycleError("compiler exploded", li.EXIT_BUILD)

        def failing_gate(iso, *, capacity, tag):
            raise li.LifecycleError("install gate failed", li.EXIT_GATE)

        for label, injected in (
            ("a failed build", {"build_candidate": broken_build}),
            ("a failed gate", {
                "build_candidate": _fake_build(tmp),
                "validate_iso": failing_gate,
            }),
        ):
            with patched(**kw, **_publish_fixture(tmp, injected)):
                try:
                    code = li.publish(clean=False, keep=5, capacity=True)
                except li.LifecycleError as exc:
                    code = exc.code
            check(f"{label} aborts publication", code != 0, f"exit {code}")
            check(f"{label} leaves the published bytes unchanged",
                  sha(kw["PUBLISHED_ISO"]) == before)
            check(f"{label} leaves the manifest unchanged",
                  json.loads(kw["PUBLISHED_MANIFEST"].read_text())["generation"] == "old")


class _Sequence:
    """source_fingerprint() stand-in that changes after the first call."""

    def __init__(self):
        self.calls = 0

    def __call__(self):
        self.calls += 1
        fp = "a" * 64 if self.calls == 1 else "b" * 64
        return {
            "fingerprint": fp, "algorithm": "test", "files": 1,
            "commit": "0" * 40, "branch": "test", "dirty": False, "dirty_files": [],
        }


def test_source_change_during_run_is_refused() -> None:
    print("a tree that moves mid-run")
    with tempfile.TemporaryDirectory() as tmpname:
        tmp = Path(tmpname)
        kw = layout(tmp)
        kw["PUBLISHED_ISO"].write_bytes(b"known-good")
        kw["PUBLISHED_MANIFEST"].write_text('{"generation": "old"}\n', encoding="utf-8")
        before = sha(kw["PUBLISHED_ISO"])
        injected = {
            "build_candidate": _fake_build(tmp),
            "validate_iso": lambda iso, *, capacity, tag: [],
        }
        fixture = _publish_fixture(tmp, injected)
        fixture["source_fingerprint"] = _Sequence()
        with patched(**kw, **fixture):
            try:
                code = li.publish(clean=False, keep=5, capacity=True)
            except li.LifecycleError as exc:
                code = exc.code
        check("a source change during build/testing is refused",
              code == li.EXIT_STALE, f"exit {code}")
        check("the stale candidate is not promoted", sha(kw["PUBLISHED_ISO"]) == before)
        check("the old manifest survives the refusal",
              json.loads(kw["PUBLISHED_MANIFEST"].read_text())["generation"] == "old")


def _fake_build(tmp: Path):
    counter = {"n": 0}

    def build(*, clean: bool):
        counter["n"] += 1
        candidates = li.CANDIDATES
        candidates.mkdir(parents=True, exist_ok=True)
        iso = candidates / f"fake-{counter['n']}.iso"
        iso.write_bytes(b"candidate-%d" % counter["n"])
        archive = candidates / f"fake-{counter['n']}.arc"
        archive.write_bytes(b"arc")
        return iso, {"mode": "test", "argv": ["make", "live"], "exit": 0,
                     "duration_s": 0.0, "log": "test", "stamp": f"s{counter['n']}"}, archive

    return build


def test_success_promotes_and_keeps_history() -> None:
    print("successful publication")
    with tempfile.TemporaryDirectory() as tmpname:
        tmp = Path(tmpname)
        kw = layout(tmp)
        generations = kw["GENERATIONS"]
        # Two older generations that must survive the run (keep=3 keeps 2 old + new).
        for stamp in ("20260101T000000Z-aaa", "20260102T000000Z-bbb"):
            old = generations / stamp
            old.mkdir(parents=True)
            (old / "mellivora-live.iso").write_bytes(b"older")
        extra = generations / "20250101T000000Z-ccc"
        extra.mkdir(parents=True)
        (extra / "mellivora-live.iso").write_bytes(b"oldest")
        # The image being replaced was built by hand, so no generation owns it.
        kw["PUBLISHED_ISO"].write_bytes(b"hand-built")
        hand_built = sha(kw["PUBLISHED_ISO"])

        injected = {
            "build_candidate": _fake_build(tmp),
            "validate_iso": lambda iso, *, capacity, tag: [
                {"name": "live", "exit": 0, "duration_s": 0.1, "log": "test", "skipped": False}
            ],
        }
        with patched(**kw, **_publish_fixture(tmp, injected)):
            code = li.publish(clean=False, keep=3, capacity=True)

        check("publication succeeds", code == li.EXIT_OK, f"exit {code}")
        published = kw["PUBLISHED_ISO"]
        check("the published image is the candidate", published.read_bytes() == b"candidate-1")
        digest = sha(published)
        manifest = json.loads(kw["PUBLISHED_MANIFEST"].read_text(encoding="utf-8"))
        check("the manifest records the published hash",
              manifest["iso"]["sha256"] == digest and manifest["qualified"] is True)
        check("the checksum file matches the image",
              kw["PUBLISHED_SUM"].read_text(encoding="utf-8").split() == [digest, "mellivora-live.iso"])
        kept = sorted(p.name for p in generations.iterdir() if p.is_dir())
        check("the new generation is stored with its manifest and checksum",
              any((generations / name / "manifest.json").is_file() and
                  (generations / name / "SHA256SUMS").is_file()
                  for name in kept if name == manifest["generation"]), repr(kept))
        check("older generations are pruned to --keep", len(kept) == 3, repr(kept))
        legacy = [name for name in kept if "-legacy-" in name]
        check("a hand-built image with no generation is preserved before replacement",
              len(legacy) == 1 and
              (generations / legacy[0] / "mellivora-live.iso").read_bytes() == b"hand-built",
              repr(kept))
        check("the manifest names the preserved previous image",
              manifest["retained_previous_generation"] == (legacy[0] if legacy else None)
              and manifest["previous_published_sha256"] == hand_built)
        check("no temporary staging file is left behind",
              not [p for p in tmp.iterdir() if p.name.startswith(".mellivora-live.iso.tmp")])


def _published_set(tmp: Path, kw: dict, *, image=b"ISO-BYTES", sum_text=None,
                   manifest=None) -> None:
    kw["PUBLISHED_ISO"].write_bytes(image)
    digest = sha(kw["PUBLISHED_ISO"])
    kw["PUBLISHED_SUM"].write_text(
        (sum_text if sum_text is not None else digest + "  mellivora-live.iso\n"),
        encoding="utf-8")
    payload = manifest if manifest is not None else {
        "iso": {"sha256": digest, "size_bytes": len(image)},
        "source": {"commit": "a" * 40, "branch": "test"},
    }
    kw["PUBLISHED_MANIFEST"].write_text(json.dumps(payload), encoding="utf-8")


def test_published_set_must_agree() -> None:
    print("the published set must describe the same bytes")
    with tempfile.TemporaryDirectory() as tmpname:
        tmp = Path(tmpname)
        kw = layout(tmp)
        with patched(**kw):
            _published_set(tmp, kw)
            info = li.verify_published()
            check("an agreeing set verifies", info["sha256"] == sha(kw["PUBLISHED_ISO"]))

            _published_set(tmp, kw, sum_text="0" * 64 + "  mellivora-live.iso\n")
            try:
                li.verify_published()
                check("a checksum that disagrees is refused", False)
            except li.LifecycleError as exc:
                check("a checksum that disagrees is refused", "checksum" in str(exc), str(exc))

            _published_set(tmp, kw, manifest={
                "iso": {"sha256": "1" * 64, "size_bytes": 9},
                "source": {"commit": "a" * 40},
            })
            try:
                li.verify_published()
                check("a manifest that disagrees is refused", False)
            except li.LifecycleError as exc:
                check("a manifest that disagrees is refused", "manifest" in str(exc), str(exc))

            _published_set(tmp, kw, manifest={"iso": {}, "source": {}})
            try:
                li.verify_published()
                check("a manifest with no source commit is refused", False)
            except li.LifecycleError as exc:
                check("a manifest with no source commit is refused",
                      "source commit" in str(exc) or "manifest" in str(exc), str(exc))

            kw["PUBLISHED_SUM"].unlink()
            _published_set(tmp, kw)
            kw["PUBLISHED_SUM"].unlink()
            try:
                li.verify_published()
                check("a published image with no checksum file is refused", False)
            except li.LifecycleError as exc:
                check("a published image with no checksum file is refused",
                      "checksum file" in str(exc), str(exc))


def test_gate_image_is_a_read_only_copy() -> None:
    print("the gates boot a read-only copy")
    with tempfile.TemporaryDirectory() as tmpname:
        tmp = Path(tmpname)
        kw = layout(tmp)
        out = tmp / ".build" / "live-iso" / "gates"
        with patched(**kw):
            _published_set(tmp, kw)
            digest = sha(kw["PUBLISHED_ISO"])
            image = li.gate_image(out)
            check("the gate image is a copy of the published bytes",
                  image.is_file() and sha(image) == digest)
            check("the gate image is read-only",
                  (image.stat().st_mode & 0o222) == 0,
                  oct(image.stat().st_mode))
            check("the published path is untouched", sha(kw["PUBLISHED_ISO"]) == digest)

            # A run that follows must be able to rebuild the copy.
            image.chmod(0o644)
            image.write_bytes(b"tampered")
            again = li.gate_image(out)
            check("a tampered gate copy is replaced from the published image",
                  sha(again) == digest)

            # An inconsistent published set blocks the gates instead of
            # quietly building something else.
            kw["PUBLISHED_SUM"].write_text("0" * 64 + "  mellivora-live.iso\n",
                                           encoding="utf-8")
            try:
                li.gate_image(out)
                check("an inconsistent published set refuses the gates", False)
            except li.LifecycleError as exc:
                check("an inconsistent published set refuses the gates",
                      "checksum" in str(exc), str(exc))

            kw["PUBLISHED_ISO"].unlink()
            try:
                li.gate_image(out)
                check("missing published ISO with sidecars refuses the gates", False)
            except li.LifecycleError as exc:
                check("missing published ISO with sidecars refuses the gates",
                      exc.code == li.EXIT_PRECONDITION, str(exc))


def test_publish_requires_capacity() -> None:
    print("publication requires capacity qualification")
    try:
        li.publish(clean=False, keep=5, capacity=False)
        check("partial validation cannot publish", False)
    except li.LifecycleError as exc:
        check("partial validation cannot publish",
              exc.code == li.EXIT_PRECONDITION and "capacity" in str(exc), str(exc))


def test_gates_do_not_build_the_published_disc() -> None:
    print("no quality gate builds the published disc")
    proc = subprocess.run(["make", "-n", "check-live", "check-install", "check-ehci-kbd"],
                          cwd=ROOT, capture_output=True, text=True)
    text = proc.stdout + proc.stderr
    check("make -n succeeds", proc.returncode == 0, text[-300:])
    check("a gate never rebuilds the live ISO", "build_live_iso.sh" not in text,
          "the gate recipe still builds the disc")
    check("a gate boots the read-only gate image",
          ".build/live-iso/gates/current/mellivora-live.iso" in text, text[-300:])
    check("a gate never writes the published path",
          "--iso mellivora-live.iso" not in text, text[-300:])


def test_build_failure_keeps_the_previous_disc() -> None:
    print("a failed live build keeps the previous disc")
    with tempfile.TemporaryDirectory() as tmpname:
        tmp = Path(tmpname)
        out = tmp / "mellivora-live.iso"
        out.write_bytes(b"QUALIFIED")
        proc = subprocess.run(
            ["bash", str(ROOT / "install" / "tools" / "build_live_iso.sh"),
             "--kernel", str(tmp / "missing-kernel.bin"),
             "--archive", str(tmp / "missing-live.arc"),
             "--out", str(out)],
            capture_output=True, text=True)
        check("a build without inputs fails", proc.returncode != 0)
        check("the qualified disc is still there, unchanged",
              out.read_bytes() == b"QUALIFIED")
        leftovers = [p.name for p in tmp.iterdir() if p.name != "mellivora-live.iso"]
        check("no staging file is left behind", leftovers == [], repr(leftovers))


def main() -> int:
    test_fingerprint_tracks_content_and_deletion()
    test_lock_is_exclusive()
    test_missing_gate_and_orphans()
    test_failure_leaves_published_image_untouched()
    test_source_change_during_run_is_refused()
    test_success_promotes_and_keeps_history()
    test_published_set_must_agree()
    test_gate_image_is_a_read_only_copy()
    test_publish_requires_capacity()
    test_gates_do_not_build_the_published_disc()
    test_build_failure_keeps_the_previous_disc()
    if FAILED:
        print(f"live iso lifecycle: {FAILED} check(s) failed")
        return 1
    print("live iso lifecycle: all checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""Automatic Mellivora OS live ISO lifecycle: build, validate, publish.

The live optical disc is a build product of the whole tree - kernel, boot
loader, C module, user programs, archive builder and Makefile. This script
makes replacing it a single, auditable operation instead of a manual `make
live` and a hopeful copy:

  * a source fingerprint over every tracked and untracked non-ignored file
    decides whether a candidate is needed and proves the tree did not change
    while it was being built or tested;
  * the candidate is built into a staging path (`make live LIVE_ISO=...`),
    hashed, tested with the genuine QEMU gates (no ALLOW_SKIP), and hashed
    again - a candidate that changed, or a gate that could not run, is
    rejected;
  * only then is `mellivora-live.iso` replaced atomically, together with a
    provenance manifest and a SHA-256 file, while the previous validated
    image is retained under .build/live-iso/generations/;
  * a lock serialises publication so two invocations cannot race.

Nothing here touches physical disks: every gate boots a disposable QEMU guest.

Usage:
    tools/live_iso.py build      [--clean] [--iso PATH]
    tools/live_iso.py validate   --iso PATH [--no-capacity]
    tools/live_iso.py publish    [--clean] [--keep N] [--no-capacity]
    tools/live_iso.py status     [--json]
    tools/live_iso.py verify-published
    tools/live_iso.py gate-image --out-dir DIR
    tools/live_iso.py watch      [--debounce SECONDS] [--interval SECONDS]
    tools/live_iso.py watch      --stop
    tools/live_iso.py fingerprint

Exit codes: 0 success, 2 precondition, 3 build failure, 4 gate failure,
5 stale source or changed candidate, 6 another publication holds the lock.
"""

from __future__ import annotations

import argparse
import datetime as _dt
import hashlib
import json
import os
import platform
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
STATE = ROOT / ".build" / "live-iso"
CANDIDATES = STATE / "candidates"
GENERATIONS = STATE / "generations"
LOGS = STATE / "logs"
GATES_ROOT = STATE / "gates"
LOCK_PATH = STATE / "publish.lock"
WATCH_PID = STATE / "watch.pid"
WATCH_STATE = STATE / "watch.json"
WATCH_LOG = LOGS / "watch.log"

PUBLISHED_ISO = ROOT / "mellivora-live.iso"
PUBLISHED_SUM = ROOT / "mellivora-live.iso.sha256"
PUBLISHED_MANIFEST = ROOT / "mellivora-live.manifest.json"

MANIFEST_SCHEMA = 1
EXIT_OK = 0
EXIT_PRECONDITION = 2
EXIT_BUILD = 3
EXIT_GATE = 4
EXIT_STALE = 5
EXIT_LOCKED = 6

# Paths that are outputs or host noise, never live ISO inputs. They are also
# ignored by Git; the filter keeps the fingerprint stable on developer machines.
FINGERPRINT_EXCLUDE = (
    ".git/",
    ".build/",
    ".DS_Store",
    "mellivora-live.iso",
    "mellivora-live.iso.sha256",
    "mellivora-live.manifest.json",
    "live.arc",
    "kernel.bin",
    "kernel.elf",
    "kernel.lst",
    "kernel_sectors.inc",
    "boot.bin",
    "boot.lst",
    "stage2.bin",
    "stage2.lst",
    "build_output.txt",
)


def lock_is_held(path: Path | None = None) -> bool:
    """True when a publication currently holds the lock (probe, do not guess)."""
    lock_path = path or LOCK_PATH
    if not lock_path.is_file():
        return False
    try:
        import fcntl
    except ImportError:  # pragma: no cover - Windows
        return lock_path.with_suffix(".owner").is_file()
    with lock_path.open("a+") as fh:
        try:
            fcntl.flock(fh.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            return True
        fcntl.flock(fh.fileno(), fcntl.LOCK_UN)
        return False


def utcnow() -> str:
    return _dt.datetime.now(_dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def say(msg: str) -> None:
    print(msg, flush=True)


class LifecycleError(RuntimeError):
    def __init__(self, message: str, code: int = EXIT_PRECONDITION):
        super().__init__(message)
        self.code = code


# --------------------------------------------------------------------------
# Hashing, fingerprinting and environment facts
# --------------------------------------------------------------------------
def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _excluded(rel: str) -> bool:
    return any(rel == pat or rel.startswith(pat) for pat in FINGERPRINT_EXCLUDE)


def _git(*args: str) -> str:
    proc = subprocess.run(
        ["git", *args], cwd=str(ROOT), capture_output=True, text=True
    )
    if proc.returncode != 0:
        raise LifecycleError(
            "git %s failed: %s" % (" ".join(args), proc.stderr.strip() or proc.stdout.strip())
        )
    return proc.stdout


def _tracked_and_untracked_files() -> list[str]:
    """Every file Git tracks plus every untracked file it does not ignore.

    Deleted and renamed sources are reflected automatically: a removed path
    disappears from the listing, so the fingerprint changes.
    """
    try:
        raw = _git("ls-files", "-z", "-co", "--exclude-standard")
        return sorted({name for name in raw.split("\0") if name})
    except (LifecycleError, FileNotFoundError):
        files = []
        for dirpath, dirnames, filenames in os.walk(ROOT):
            dirnames[:] = [
                d for d in dirnames if d not in (".git", ".build", "__pycache__", ".mypy_cache")
            ]
            for name in filenames:
                rel = str(Path(dirpath, name).relative_to(ROOT))
                if not _excluded(rel):
                    files.append(rel)
        return sorted(files)


def source_fingerprint() -> dict:
    entries = []
    missing = []
    names = _tracked_and_untracked_files()
    for rel in names:
        if _excluded(rel):
            continue
        path = ROOT / rel
        if not path.is_file():
            missing.append(rel)
            continue
        entries.append((rel, sha256_file(path)))
    h = hashlib.sha256()
    for rel, digest in entries:
        h.update(rel.encode())
        h.update(b"\0")
        h.update(digest.encode())
        h.update(b"\n")

    info = {
        "fingerprint": h.hexdigest(),
        "algorithm": "sha256 over sorted `path NUL sha256(content) LF`",
        "files": len(entries),
        "missing_tracked": missing,
        "recorded_utc": utcnow(),
    }
    try:
        info["commit"] = _git("rev-parse", "HEAD").strip()
        info["branch"] = _git("rev-parse", "--abbrev-ref", "HEAD").strip()
        dirty = [ln for ln in _git("status", "--porcelain").splitlines() if ln.strip()]
        info["dirty"] = bool(dirty)
        info["dirty_files"] = dirty
    except (LifecycleError, FileNotFoundError):
        info.update(commit=None, branch=None, dirty=None, dirty_files=[])
    return info


def command_version(argv: list[str]) -> str | None:
    try:
        proc = subprocess.run(argv, capture_output=True, text=True, timeout=20)
    except (OSError, subprocess.SubprocessError):
        return None
    text = (proc.stdout or "") + (proc.stderr or "")
    line = next((ln.strip() for ln in text.splitlines() if ln.strip()), "")
    return line or None


def toolchain_report() -> dict:
    cc = os.environ.get("CC") or "i686-elf-gcc"
    return {
        "nasm": command_version(["nasm", "-v"]),
        "xorriso": command_version(["xorriso", "-version"]),
        "python": platform.python_version(),
        "make": command_version(["make", "--version"]),
        "cc": command_version([cc, "--version"]),
        "qemu": command_version(["qemu-system-x86_64", "--version"]),
    }


def find_qemu() -> str | None:
    found = shutil.which("qemu-system-x86_64")
    if found:
        return found
    local = Path.home() / ".local" / "bin" / "qemu-system-x86_64"
    return str(local) if local.is_file() and os.access(local, os.X_OK) else None


def require_tools(with_qemu: bool) -> None:
    missing = [t for t in ("make", "nasm", "xorriso") if shutil.which(t) is None]
    if shutil.which("git") is None:
        missing.append("git")
    if with_qemu and find_qemu() is None:
        missing.append("qemu-system-x86_64")
    if missing:
        raise LifecycleError(
            "required tools missing: " + ", ".join(missing) + " (no gate may be skipped)"
        )


# --------------------------------------------------------------------------
# Locking
# --------------------------------------------------------------------------
class PublishLock:
    """Exclusive, advisory publication lock.

    POSIX uses fcntl.flock (released by the kernel if the process dies);
    elsewhere an O_EXCL lock file with a live-PID check is used.
    """

    def __init__(self, path: Path | None = None):
        self.path = path or LOCK_PATH
        self._handle = None

    def __enter__(self) -> "PublishLock":
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self._handle = self.path.open("a+")
        try:
            import fcntl  # POSIX

            try:
                fcntl.flock(self._handle.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
            except BlockingIOError:
                raise LifecycleError(
                    "another publication holds %s; refusing to race" % self.path,
                    EXIT_LOCKED,
                )
        except ImportError:  # pragma: no cover - Windows
            marker = self.path.with_suffix(".owner")
            try:
                fd = os.open(str(marker), os.O_CREAT | os.O_EXCL | os.O_WRONLY)
            except FileExistsError:
                raise LifecycleError(
                    "another publication holds %s; refusing to race" % self.path,
                    EXIT_LOCKED,
                )
            os.write(fd, str(os.getpid()).encode())
            os.close(fd)
            self._owner_marker = marker
        self._handle.seek(0)
        self._handle.truncate()
        self._handle.write("pid=%d started=%s\n" % (os.getpid(), utcnow()))
        self._handle.flush()
        return self

    def __exit__(self, *_exc) -> None:
        marker = getattr(self, "_owner_marker", None)
        if marker is not None:
            marker.unlink(missing_ok=True)
        if self._handle is not None:
            self._handle.close()
            self._handle = None
        # The lock file itself is left in place: the kernel drops the flock when
        # the holder exits, so a leftover file is not evidence of a holder (and
        # unlinking it would race a process that already opened it).


# --------------------------------------------------------------------------
# Commands
# --------------------------------------------------------------------------
def _run_logged(argv: list[str], log_path: Path, timeout: int, env: dict | None = None) -> dict:
    """Run argv, stream its output to stdout, and keep a full log file."""
    log_path.parent.mkdir(parents=True, exist_ok=True)
    started = time.monotonic()
    merged_env = os.environ.copy()
    for skip in ("LIVE_ALLOW_SKIP", "INSTALL_ALLOW_SKIP", "CAPACITY_ALLOW_SKIP"):
        merged_env.pop(skip, None)
    merged_env["PYTHONUNBUFFERED"] = "1"
    if env:
        merged_env.update(env)
    with log_path.open("w", encoding="utf-8") as log:
        log.write("$ %s\n" % " ".join(argv))
        proc = subprocess.Popen(
            argv,
            cwd=str(ROOT),
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            env=merged_env,
            start_new_session=True,
        )
        deadline = time.monotonic() + timeout
        exit_code = None
        try:
            assert proc.stdout is not None
            fd = proc.stdout.fileno()
            while True:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    raise subprocess.TimeoutExpired(argv, timeout)
                # select() lets a gate that prints a partial line (a progress
                # "PASS ..." without a newline) still reach the console, and
                # keeps the timeout meaningful when a guest wedges.
                try:
                    import select

                    ready, _, _ = select.select([fd], [], [], min(remaining, 1.0))
                    if not ready:
                        continue
                except ImportError:  # pragma: no cover - Windows
                    pass
                chunk = os.read(fd, 65536)
                if not chunk:
                    break
                text = chunk.decode("utf-8", "replace")
                sys.stdout.write(text)
                sys.stdout.flush()
                log.write(text)
            proc.wait()
            exit_code = proc.returncode
        except subprocess.TimeoutExpired:
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except OSError:
                proc.kill()
            proc.wait()
            log.write("\n[tools/live_iso.py] TIMEOUT after %ds\n" % timeout)
            exit_code = 124
        finally:
            if proc.stdout is not None:
                proc.stdout.close()
    return {
        "argv": argv,
        "exit": exit_code,
        "duration_s": round(time.monotonic() - started, 1),
        "log": str(log_path.relative_to(ROOT)),
    }


def assert_live_iso_overridable() -> None:
    """Prove `make live LIVE_ISO=<path>` honours the override before relying on it."""
    probe = STATE / "override-probe.iso"
    proc = subprocess.run(
        ["make", "--no-print-directory", "-n", "live", "LIVE_ISO=%s" % probe],
        cwd=str(ROOT),
        capture_output=True,
        text=True,
    )
    if proc.returncode != 0:
        raise LifecycleError("`make -n live` failed: " + proc.stderr.strip())
    if str(probe) not in proc.stdout:
        raise LifecycleError(
            "LIVE_ISO is not overridable: `make -n live LIVE_ISO=%s` did not pass it through"
            % probe
        )


def expected_programs() -> set[str]:
    """The binaries `make live` is supposed to stage, from the Makefile itself."""
    proc = subprocess.run(
        ["make", "-s", "--no-print-directory", "live-programs"],
        cwd=str(ROOT),
        capture_output=True,
        text=True,
    )
    if proc.returncode != 0:
        raise LifecycleError("`make live-programs` failed: " + proc.stderr.strip())
    return {ln.strip() for ln in proc.stdout.splitlines() if ln.strip()}


def orphan_programs() -> list[str]:
    """Staged binaries with no producer left in the Makefile.

    A deleted or renamed program source would otherwise keep shipping in the
    live archive because the archive builder lists the directory, not the
    Makefile.
    """
    expected = expected_programs()
    staged = {"programs/%s" % p.name for p in (ROOT / "programs").glob("*.bin")}
    return sorted(staged - expected)


def build_candidate(*, clean: bool) -> tuple[Path, dict, Path]:
    """Build a candidate ISO and return (iso, build record, archive)."""
    CANDIDATES.mkdir(parents=True, exist_ok=True)
    stamp = _dt.datetime.now(_dt.timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    tag = "%s-%s" % (stamp, uuid.uuid4().hex[:8])
    candidate = CANDIDATES / ("mellivora-live.%s.iso" % tag)
    archive = CANDIDATES / ("live.%s.arc" % tag)
    log_path = LOGS / ("build-%s.log" % tag)

    if clean:
        STATE.mkdir(parents=True, exist_ok=True)
        fp = source_fingerprint()
        if fp.get("dirty"):
            raise LifecycleError(
                "clean build requested but the tree is dirty; commit or use an in-place build"
            )
        tmpdir = Path(tempfile.mkdtemp(prefix="mellivora-clean-", dir=str(STATE)))
        worktree = tmpdir / "src"
        subprocess.run(
            ["git", "worktree", "add", "--detach", str(worktree), "HEAD"],
            cwd=str(ROOT),
            check=True,
            capture_output=True,
            text=True,
        )
        try:
            record = _run_logged(
                [
                    "make",
                    "--no-print-directory",
                    "-C",
                    str(worktree),
                    "live",
                    "LIVE_ISO=%s" % candidate,
                    "LIVE_ARC=%s" % archive,
                ],
                log_path,
                timeout=7200,
            )
        finally:
            subprocess.run(
                ["git", "worktree", "remove", "--force", str(worktree)],
                cwd=str(ROOT),
                capture_output=True,
                text=True,
            )
            shutil.rmtree(tmpdir, ignore_errors=True)
        record["mode"] = "clean-worktree"
        record["worktree"] = "git worktree of HEAD"
    else:
        record = _run_logged(
            [
                "make",
                "--no-print-directory",
                "live",
                "LIVE_ISO=%s" % candidate,
                "LIVE_ARC=%s" % archive,
            ],
            log_path,
            timeout=7200,
        )
        record["mode"] = "in-place"

    record["stamp"] = tag
    if record["exit"] != 0:
        raise LifecycleError(
            "build failed (exit %s); see %s" % (record["exit"], record["log"]), EXIT_BUILD
        )
    if not candidate.is_file() or candidate.stat().st_size == 0:
        raise LifecycleError("build reported success but %s is missing" % candidate, EXIT_BUILD)
    return candidate, record, archive


GATES = {
    "live": ("tests/test_live.py", 3600, "live optical boot, RAM root, volatility, sentinel disk"),
    "install": ("tests/test_install.py", 5400, "native file-by-file install, boot, refusal, fault"),
    "ehci": ("tests/test_ehci_keyboard.py", 3600, "EHCI USB keyboard on an i8042-less machine"),
    "capacity": ("tests/test_capacity.py", 10800, "install matrix from 17 MiB to the 2 GiB ceiling"),
}


def gate_list(capacity: bool) -> list[str]:
    return ["live", "install", "ehci"] + (["capacity"] if capacity else [])


def assert_gates_present(capacity: bool) -> None:
    """A missing gate is a missing check, so refuse before building anything."""
    missing = []
    for name in gate_list(capacity):
        spec = GATES.get(name)
        if spec is None:
            missing.append(name)
        elif not (ROOT / spec[0]).is_file():
            missing.append(spec[0])
    if missing:
        raise LifecycleError(
            "required gate script(s) missing: " + ", ".join(missing) + "; nothing is published",
            EXIT_GATE,
        )


def validate_iso(iso: Path, *, capacity: bool, tag: str) -> list[dict]:
    """Run the genuine gates against iso. Any skip or failure is fatal."""
    results = []
    for name in gate_list(capacity):
        script, timeout, purpose = GATES[name]
        script_path = ROOT / script
        if not script_path.is_file():
            raise LifecycleError("required gate %s (%s) is missing" % (name, script), EXIT_GATE)
        say(":: gate %-8s %s" % (name, purpose))
        result = _run_logged(
            [sys.executable, script, "--iso", str(iso)],
            LOGS / ("gate-%s-%s.log" % (tag, name)),
            timeout=timeout,
        )
        result.update(name=name, purpose=purpose, skipped=False)
        results.append(result)
        if result["exit"] != 0:
            raise LifecycleError(
                "gate %s failed (exit %s); see %s" % (name, result["exit"], result["log"]),
                EXIT_GATE,
            )
    return results


def _write_json_atomic(path: Path, payload: dict) -> None:
    tmp = path.with_name(path.name + ".tmp-%d" % os.getpid())
    tmp.write_text(json.dumps(payload, indent=2, sort_keys=False) + "\n", encoding="utf-8")
    os.replace(tmp, path)


def _published_manifest() -> dict | None:
    if PUBLISHED_MANIFEST.is_file():
        try:
            return json.loads(PUBLISHED_MANIFEST.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return None
    return None


def verify_published() -> dict:
    """Prove the three published files describe the same bytes.

    A published disc whose checksum or manifest disagrees with the image is not
    a disc at all: some later build replaced the bytes and left the provenance
    behind. Callers that are about to boot it, package it or copy it call this
    first and refuse rather than use the wrong artifact.
    """
    if not PUBLISHED_ISO.is_file():
        raise LifecycleError("no published live ISO at %s" % PUBLISHED_ISO, EXIT_PRECONDITION)
    digest = sha256_file(PUBLISHED_ISO)
    size = PUBLISHED_ISO.stat().st_size
    if size <= 0:
        raise LifecycleError("published live ISO is empty: %s" % PUBLISHED_ISO, EXIT_PRECONDITION)
    if not PUBLISHED_SUM.is_file():
        raise LifecycleError(
            "published live ISO has no checksum file (%s)" % PUBLISHED_SUM.name,
            EXIT_PRECONDITION,
        )
    recorded = PUBLISHED_SUM.read_text(encoding="utf-8").split()
    if not recorded:
        raise LifecycleError("checksum file is empty: %s" % PUBLISHED_SUM.name, EXIT_PRECONDITION)
    if recorded[0].lower() != digest:
        raise LifecycleError(
            "published live ISO does not match its checksum: image %s, %s says %s"
            % (digest, PUBLISHED_SUM.name, recorded[0]),
            EXIT_PRECONDITION,
        )
    manifest = _published_manifest()
    if manifest is None:
        raise LifecycleError(
            "published live ISO has no readable manifest (%s)" % PUBLISHED_MANIFEST.name,
            EXIT_PRECONDITION,
        )
    iso_field = manifest.get("iso") or {}
    if iso_field.get("sha256") != digest:
        raise LifecycleError(
            "published live ISO does not match its manifest: image %s, manifest says %s"
            % (digest, iso_field.get("sha256")),
            EXIT_PRECONDITION,
        )
    if iso_field.get("size_bytes") not in (None, size):
        raise LifecycleError(
            "published live ISO size disagrees with its manifest: %d vs %s"
            % (size, iso_field.get("size_bytes")),
            EXIT_PRECONDITION,
        )
    if not (manifest.get("source") or {}).get("commit"):
        raise LifecycleError(
            "published manifest does not name the source commit", EXIT_PRECONDITION
        )
    return {"iso": PUBLISHED_ISO, "sha256": digest, "size": size, "manifest": manifest}


def gate_image(out_root: Path) -> Path:
    """Return a read-only copy for the gates to boot.

    The gates must never build into, or write to, the published path: a test
    that rebuilds the disc replaces qualified bytes with an unqualified build
    and leaves the checksum and manifest describing a file that no longer
    exists. So a published disc is verified and copied aside, and a tree with
    no published disc builds a candidate that the published path never sees.
    """
    out_root = Path(out_root)
    if any(p.exists() for p in (PUBLISHED_ISO, PUBLISHED_SUM, PUBLISHED_MANIFEST)):
        info = verify_published()
        digest = info["sha256"]
        target = out_root / "current" / PUBLISHED_ISO.name
        target.parent.mkdir(parents=True, exist_ok=True)
        if not target.is_file() or sha256_file(target) != digest:
            tmp = target.with_name(target.name + ".tmp-%d" % os.getpid())
            shutil.copyfile(PUBLISHED_ISO, tmp)
            os.replace(tmp, target)
        target.chmod(0o444)
        if sha256_file(target) != digest:
            raise LifecycleError(
                "gate copy does not match the published image", EXIT_PRECONDITION
            )
        say(":: gate image %s (published, sha256 %s)" % (target, digest[:16]))
        return target

    require_tools(with_qemu=False)
    candidate, record, archive = build_candidate(clean=False)
    archive.unlink(missing_ok=True)
    digest = sha256_file(candidate)
    target = out_root / "current" / PUBLISHED_ISO.name
    target.parent.mkdir(parents=True, exist_ok=True)
    tmp = target.with_name(target.name + ".tmp-%d" % os.getpid())
    shutil.copyfile(candidate, tmp)
    os.replace(tmp, target)
    target.chmod(0o444)
    candidate.unlink(missing_ok=True)
    say(":: gate image %s (built for a tree with no published disc, sha256 %s)"
        % (target, digest[:16]))
    return target


def publish(*, clean: bool, keep: int, capacity: bool) -> int:
    if not capacity:
        raise LifecycleError("publication requires the capacity matrix", EXIT_PRECONDITION)
    require_tools(with_qemu=True)
    assert_live_iso_overridable()
    assert_gates_present(capacity)

    orphans = orphan_programs()
    if orphans:
        raise LifecycleError(
            "staged binaries with no Makefile producer (deleted/renamed source would ship): "
            + ", ".join(orphans)
            + " - remove them or run `make clean`"
        )

    with PublishLock():
        started = utcnow()
        before = source_fingerprint()
        say(":: source %s%s on %s" % (
            before["fingerprint"][:16],
            " (dirty)" if before.get("dirty") else "",
            (before.get("branch") or "?") + "@" + (before.get("commit") or "?")[:12],
        ))
        previous = _published_manifest()
        previous_sha = None
        if PUBLISHED_ISO.is_file():
            previous_sha = sha256_file(PUBLISHED_ISO)

        candidate, build_record, archive = build_candidate(clean=clean)
        candidate_sha = sha256_file(candidate)
        size = candidate.stat().st_size
        if size <= 0:
            raise LifecycleError("candidate is empty", EXIT_STALE)
        say(":: candidate %s (%d bytes) sha256 %s" % (candidate.name, size, candidate_sha))

        tests = validate_iso(candidate, capacity=capacity, tag=build_record["stamp"])

        after_sha = sha256_file(candidate)
        if after_sha != candidate_sha:
            raise LifecycleError(
                "candidate changed during the gates (%s -> %s); rejecting"
                % (candidate_sha, after_sha),
                EXIT_STALE,
            )
        after = source_fingerprint()
        if after["fingerprint"] != before["fingerprint"]:
            raise LifecycleError(
                "source changed during build/validation; not promoting a stale build",
                EXIT_STALE,
            )

        generation = "%s-%s" % (
            _dt.datetime.now(_dt.timezone.utc).strftime("%Y%m%dT%H%M%SZ"),
            before["fingerprint"][:12],
        )
        gen_dir = GENERATIONS / generation
        gen_dir.mkdir(parents=True, exist_ok=False)
        stored_iso = gen_dir / "mellivora-live.iso"
        shutil.move(str(candidate), stored_iso)
        archive.unlink(missing_ok=True)

        retained = _retain_previous_published(PUBLISHED_ISO, previous_sha, generation)

        # Copy into place, verify, then atomically replace the published file.
        staging = ROOT / (".mellivora-live.iso.tmp-%d" % os.getpid())
        shutil.copyfile(stored_iso, staging)
        if sha256_file(staging) != candidate_sha:
            staging.unlink(missing_ok=True)
            raise LifecycleError("staged copy does not match the validated candidate", EXIT_STALE)
        os.replace(staging, PUBLISHED_ISO)

        manifest = {
            "schema": MANIFEST_SCHEMA,
            "generation": generation,
            "published_iso": PUBLISHED_ISO.name,
            "iso": {
                "sha256": candidate_sha,
                "size_bytes": size,
            },
            "source": {
                "commit": before.get("commit"),
                "branch": before.get("branch"),
                "dirty": before.get("dirty"),
                "dirty_files": before.get("dirty_files", []),
                "fingerprint": before["fingerprint"],
                "fingerprint_algorithm": before["algorithm"],
                "files_hashed": before["files"],
            },
            "build": build_record,
            "toolchain": toolchain_report(),
            "host": {
                "platform": platform.platform(),
                "machine": platform.machine(),
                "qemu": find_qemu(),
            },
            "gates": tests,
            "capacity_gate": capacity,
            "qualified": True,
            "previous_published_sha256": previous_sha,
            "previous_generation": (previous or {}).get("generation"),
            "retained_previous_generation": retained,
            "started_utc": started,
            "finished_utc": utcnow(),
        }
        _write_json_atomic(gen_dir / "manifest.json", manifest)
        (gen_dir / "SHA256SUMS").write_text(
            "%s  mellivora-live.iso\n" % candidate_sha, encoding="utf-8"
        )
        _write_json_atomic(PUBLISHED_MANIFEST, manifest)
        PUBLISHED_SUM.write_text(
            "%s  %s\n" % (candidate_sha, PUBLISHED_ISO.name), encoding="utf-8"
        )

        _prune_generations(keep)
        say("")
        say("published %s" % PUBLISHED_ISO.relative_to(ROOT))
        say("  sha256      %s" % candidate_sha)
        say("  size        %d bytes" % size)
        say("  generation  .build/live-iso/generations/%s" % generation)
        say("  manifest    %s" % PUBLISHED_MANIFEST.relative_to(ROOT))
        say("  gates       %s" % ", ".join(g["name"] for g in tests))
        return EXIT_OK


def _retain_previous_published(published: Path, published_sha: str, stamp: str) -> str | None:
    """Keep a published image that no generation owns (e.g. a hand-built disc).

    A validated image is already stored inside its own generation, so this is
    a no-op there. On the first automated publication the image being replaced
    may be one a maintainer built by hand; it is copied aside rather than
    dropped, so "the previous image" survives its first replacement.
    """
    if not published.is_file() or not published_sha:
        return None
    for candidate in GENERATIONS.glob("*/mellivora-live.iso"):
        if sha256_file(candidate) == published_sha:
            return None
    dest = GENERATIONS / ("%s-legacy-%s" % (stamp, published_sha[:12]))
    dest.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(published, dest / "mellivora-live.iso")
    if sha256_file(dest / "mellivora-live.iso") != published_sha:
        raise LifecycleError("could not preserve the previous published image", EXIT_STALE)
    (dest / "SHA256SUMS").write_text(
        "%s  mellivora-live.iso\n" % published_sha, encoding="utf-8"
    )
    _write_json_atomic(
        dest / "manifest.json",
        {
            "schema": MANIFEST_SCHEMA,
            "generation": dest.name,
            "role": "preserved pre-publication image",
            "iso": {"sha256": published_sha, "size_bytes": (dest / "mellivora-live.iso").stat().st_size},
            "note": "Copied aside because no validated generation contained these bytes.",
            "preserved_utc": utcnow(),
        },
    )
    return dest.name


def _prune_generations(keep: int) -> None:
    if keep <= 0 or not GENERATIONS.is_dir():
        return
    dirs = sorted(p for p in GENERATIONS.iterdir() if p.is_dir())
    for old in dirs[:-keep]:
        shutil.rmtree(old, ignore_errors=True)


def status(as_json: bool) -> int:
    manifest = _published_manifest()
    current_fp = source_fingerprint()
    report = {
        "published_iso": str(PUBLISHED_ISO) if PUBLISHED_ISO.is_file() else None,
        "published_sha256": sha256_file(PUBLISHED_ISO) if PUBLISHED_ISO.is_file() else None,
        "published_size_bytes": PUBLISHED_ISO.stat().st_size if PUBLISHED_ISO.is_file() else None,
        "manifest": manifest,
        "current_source_fingerprint": current_fp["fingerprint"],
        "published_source_fingerprint": (manifest or {}).get("source", {}).get("fingerprint"),
        "up_to_date": bool(
            manifest
            and manifest.get("source", {}).get("fingerprint") == current_fp["fingerprint"]
            and PUBLISHED_ISO.is_file()
            and sha256_file(PUBLISHED_ISO) == manifest.get("iso", {}).get("sha256")
        ),
        "lock_held": lock_is_held(),
        "generations": sorted(
            p.name for p in GENERATIONS.iterdir() if p.is_dir()
        ) if GENERATIONS.is_dir() else [],
        "watcher": _watcher_status(),
    }
    if as_json:
        print(json.dumps(report, indent=2))
        return EXIT_OK
    if report["published_iso"]:
        say("published   %s" % report["published_iso"])
        say("  sha256    %s" % report["published_sha256"])
        say("  size      %d bytes" % report["published_size_bytes"])
        say("  up to date %s" % ("yes" if report["up_to_date"] else "NO - rebuild needed"))
    else:
        say("published   (none)")
    if manifest:
        src = manifest.get("source", {})
        say("  source    %s@%s%s" % (
            src.get("branch"), (src.get("commit") or "")[:12],
            " (dirty)" if src.get("dirty") else "",
        ))
        say("  generation %s" % manifest.get("generation"))
        say("  gates     %s" % ", ".join(g.get("name", "?") for g in manifest.get("gates", [])))
    for gen in report["generations"]:
        say("generation  %s" % gen)
    if report["lock_held"]:
        say("lock        held")
    return EXIT_OK


# --------------------------------------------------------------------------
# Watcher: explicit start/stop, debounced, never on every keystroke
# --------------------------------------------------------------------------
def _read_pid() -> int | None:
    try:
        return int(WATCH_PID.read_text().strip())
    except (OSError, ValueError):
        return None


def _alive(pid: int) -> bool:
    try:
        os.kill(pid, 0)
        return True
    except ProcessLookupError:
        return False
    except PermissionError:
        return True


def _watcher_status() -> dict:
    pid = _read_pid()
    return {"pid": pid, "running": bool(pid and _alive(pid))}


def stop_watcher() -> int:
    pid = _read_pid()
    if not pid or not _alive(pid):
        WATCH_PID.unlink(missing_ok=True)
        say("watcher is not running")
        return EXIT_OK
    os.kill(pid, signal.SIGTERM)
    for _ in range(50):
        if not _alive(pid):
            break
        time.sleep(0.1)
    WATCH_PID.unlink(missing_ok=True)
    say("watcher stopped (pid %d)" % pid)
    return EXIT_OK


def _watch_log(msg: str) -> None:
    WATCH_LOG.parent.mkdir(parents=True, exist_ok=True)
    line = "%s %s\n" % (utcnow(), msg)
    with WATCH_LOG.open("a", encoding="utf-8") as f:
        f.write(line)
    sys.stdout.write(line)
    sys.stdout.flush()


def watch(*, debounce: float, interval: float, clean: bool, capacity: bool) -> int:
    STATE.mkdir(parents=True, exist_ok=True)
    existing = _read_pid()
    if existing and _alive(existing):
        raise LifecycleError("watcher already running (pid %d)" % existing, EXIT_LOCKED)
    WATCH_PID.write_text(str(os.getpid()), encoding="utf-8")

    state: dict = {}
    if WATCH_STATE.is_file():
        try:
            state = json.loads(WATCH_STATE.read_text(encoding="utf-8"))
        except ValueError:
            state = {}
    _watch_log(
        "watch started pid=%d debounce=%.0fs interval=%.0fs clean=%s capacity=%s"
        % (os.getpid(), debounce, interval, clean, capacity)
    )

    stopping = {"flag": False}

    def _on_signal(signum, _frame):
        stopping["flag"] = True

    for sig in (signal.SIGINT, signal.SIGTERM):
        try:
            signal.signal(sig, _on_signal)
        except (OSError, ValueError):
            pass

    last_fp = None
    changed_at = None
    last_attempted = state.get("last_attempted_fingerprint")

    try:
        while not stopping["flag"]:
            try:
                fp = source_fingerprint()["fingerprint"]
            except LifecycleError as exc:
                _watch_log("fingerprint failed: %s" % exc)
                time.sleep(interval)
                continue
            if fp != last_fp:
                last_fp = fp
                changed_at = time.monotonic()
                _watch_log("source changed (%s); debouncing" % fp[:12])
            elif (
                changed_at is not None
                and time.monotonic() - changed_at >= debounce
                and fp != last_attempted
            ):
                _watch_log("source stable for %.0fs; publishing" % debounce)
                try:
                    code = publish(clean=clean, keep=5, capacity=capacity)
                    _watch_log("publish finished with exit %d" % code)
                except LifecycleError as exc:
                    code = exc.code
                    _watch_log("publish refused (exit %d): %s" % (exc.code, exc))
                last_attempted = fp
                state["last_attempted_fingerprint"] = fp
                state["last_attempted_utc"] = utcnow()
                state["last_exit"] = code
                _write_json_atomic(WATCH_STATE, state)
                _watch_log("waiting for the next source change")
            time.sleep(interval)
    finally:
        WATCH_PID.unlink(missing_ok=True)
        _watch_log("watch stopped")
    return EXIT_OK


# --------------------------------------------------------------------------
# CLI
# --------------------------------------------------------------------------
def _add_common(p: argparse.ArgumentParser) -> None:
    p.add_argument("--clean", action="store_true", help="build in an isolated git worktree of HEAD")
    p.add_argument("--no-capacity", action="store_true", help="skip the capacity matrix (marks the result partial)")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest="command", required=True)

    p_build = sub.add_parser("build", help="build a staged candidate ISO")
    _add_common(p_build)
    p_build.add_argument("--iso", help="write the candidate here instead of .build/live-iso/candidates/")

    p_val = sub.add_parser("validate", help="run the gates against an existing ISO")
    p_val.add_argument("--iso", required=True)
    p_val.add_argument("--no-capacity", action="store_true")

    p_pub = sub.add_parser("publish", help="build, validate and atomically publish")
    _add_common(p_pub)
    p_pub.add_argument("--keep", type=int, default=5, help="generations to retain (default 5)")

    p_status = sub.add_parser("status", help="show the published ISO and whether the tree is newer")
    p_status.add_argument("--json", action="store_true")

    p_watch = sub.add_parser("watch", help="debounced watcher that republishes after source settles")
    p_watch.add_argument("--stop", action="store_true", help="stop a running watcher")
    p_watch.add_argument("--debounce", type=float, default=120.0)
    p_watch.add_argument("--interval", type=float, default=2.0)
    p_watch.add_argument("--clean", action="store_true")
    p_watch.add_argument("--no-capacity", action="store_true")

    sub.add_parser("verify-published",
                   help="prove the published ISO, checksum and manifest agree")
    p_gate = sub.add_parser("gate-image",
                            help="copy (or build) a read-only image for the gates to boot")
    p_gate.add_argument("--out-dir", default=str(GATES_ROOT))

    sub.add_parser("fingerprint", help="print the current source fingerprint")

    args = parser.parse_args(argv)

    try:
        if args.command == "fingerprint":
            print(json.dumps(source_fingerprint(), indent=2))
            return EXIT_OK
        if args.command == "verify-published":
            info = verify_published()
            say("verified    %s" % info["iso"])
            say("  sha256    %s" % info["sha256"])
            say("  size      %d bytes" % info["size"])
            src = info["manifest"].get("source") or {}
            say("  source    %s@%s" % (src.get("branch"), (src.get("commit") or "")[:12]))
            return EXIT_OK
        if args.command == "gate-image":
            print(gate_image(Path(args.out_dir).resolve()))
            return EXIT_OK
        if args.command == "status":
            return status(args.json)
        if args.command == "build":
            require_tools(with_qemu=False)
            assert_live_iso_overridable()
            iso, record, archive = build_candidate(clean=args.clean)
            if args.iso:
                target = Path(args.iso).resolve()
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.move(str(iso), target)
                iso = target
            archive.unlink(missing_ok=True)
            say(":: candidate %s" % iso)
            say(":: sha256    %s" % sha256_file(iso))
            say(":: size      %d bytes" % iso.stat().st_size)
            say(":: build     %s (%ss, %s)" % (record["mode"], record["duration_s"], record["log"]))
            return EXIT_OK
        if args.command == "validate":
            require_tools(with_qemu=True)
            iso = Path(args.iso).resolve()
            if not iso.is_file():
                raise LifecycleError("ISO not found: %s" % iso)
            if iso == PUBLISHED_ISO.resolve():
                verify_published()
            before = sha256_file(iso)
            results = validate_iso(iso, capacity=not args.no_capacity, tag="manual")
            after = sha256_file(iso)
            if after != before:
                raise LifecycleError("ISO changed during validation", EXIT_STALE)
            say("validated %s sha256 %s" % (iso, after))
            for r in results:
                say("  %-9s exit %d in %ss" % (r["name"], r["exit"], r["duration_s"]))
            return EXIT_OK
        if args.command == "publish":
            return publish(clean=args.clean, keep=args.keep, capacity=not args.no_capacity)
        if args.command == "watch":
            if args.stop:
                return stop_watcher()
            return watch(
                debounce=args.debounce,
                interval=args.interval,
                clean=args.clean,
                capacity=not args.no_capacity,
            )
    except LifecycleError as exc:
        print("live-iso: %s" % exc, file=sys.stderr, flush=True)
        return exc.code
    except KeyboardInterrupt:
        print("live-iso: interrupted", file=sys.stderr, flush=True)
        return 130
    return EXIT_OK


if __name__ == "__main__":
    sys.exit(main())

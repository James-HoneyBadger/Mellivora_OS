#!/usr/bin/env bash
#
# test_runtime.sh - QEMU runtime regression matrix for Mellivora OS.
#
# Boots the disk image headless, drives the shell over COM1 with
# tools/qemu_drive.py, and asserts that real user-mode workloads behave:
#
#   * a flat binary runs and returns to the prompt
#   * time syscalls report plausible values
#   * the syscall validation suite passes
#   * fork + exec + waitpid works inside a task (the foreground task model)
#   * a background job is reaped after it exits
#   * DHCP + DNS complete against QEMU's user-mode network
#
# Every case also rejects "CPU EXCEPTION" on COM1: the kernel recovers from
# faults by returning to the shell prompt, so a prompt alone proves nothing.
#
# Usage:  tests/test_runtime.sh [image]
#
# Env:
#   RUNTIME_ALLOW_SKIP=1   exit 0 instead of failing when QEMU is missing
#   RUNTIME_TIMEOUT=90     per-case timeout in seconds (default 90)
#   RUNTIME_FSCK=1         run tools/fsck_hbfs.py on the private volume after every case
#                          and stop at the first case that leaves it damaged,
#                          naming that case. A full run with this on is the slow
#                          way to find which workload corrupts the filesystem;
#                          one damaged volume then costs one bisect, not one
#                          investigation.
#
# Exits 0 on success, 1 on failure.

set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
IMAGE="${1:-${RUNTIME_IMAGE:-$ROOT/mellivora.img}}"
CASE_ARGS=()
CASE_TIMEOUT="${RUNTIME_TIMEOUT:-90}"
DRIVE="$ROOT/tools/qemu_drive.py"

fail() {
    printf '  FAIL  %s\n' "$*" >&2
    exit 1
}

find_qemu() {
    if [ -n "${QEMU:-}" ]; then
        printf '%s' "$QEMU"
        return 0
    fi
    local c
    for c in qemu-system-x86_64 qemu-system-i386; do
        if command -v "$c" >/dev/null 2>&1; then
            command -v "$c"
            return 0
        fi
    done
    if [ -x "$HOME/.local/bin/qemu-system-x86_64" ]; then
        printf '%s' "$HOME/.local/bin/qemu-system-x86_64"
        return 0
    fi
    if [ -x /usr/bin/flatpak-spawn ]; then
        printf '%s' '/usr/bin/flatpak-spawn --host qemu-system-x86_64'
        return 0
    fi
    return 1
}

if ! find_qemu >/dev/null; then
    if [ "${RUNTIME_ALLOW_SKIP:-0}" = "1" ]; then
        echo "  SKIP  runtime tests: no QEMU found on this host"
        exit 0
    fi
    fail "runtime tests: no QEMU found. Install qemu-system-x86, or set RUNTIME_ALLOW_SKIP=1."
fi

[ -f "$DRIVE" ] || fail "runtime tests: missing $DRIVE"
[ -f "$IMAGE" ] || fail "runtime tests: disk image not found: $IMAGE (run 'make full' first)"

# Keep this intentionally stateful suite on its own disposable disk. Later
# tests (notably the two-VM firewall test) must start from the supplied
# image, not from accounts, shares or firewall rules written by this suite.
# Copy-on-write or sparse copying avoids allocating the whole raw disk where
# the host supports it. Never fall back to writing the source image.
runtime_dir="$(mktemp -d)" || fail "cannot create private runtime directory"
trap 'rm -rf "$runtime_dir"' EXIT
runtime_image="$runtime_dir/runtime.img"
if [ "$(uname -s)" = Darwin ]; then
    cp -c "$IMAGE" "$runtime_image" || cp "$IMAGE" "$runtime_image" ||
        fail "cannot copy runtime disk"
else
    cp --reflink=auto --sparse=always "$IMAGE" "$runtime_image" ||
        fail "cannot copy runtime disk"
fi
IMAGE="$runtime_image"


failures=0

# A machine keeps its settings, so a run that follows another one starts with
# whatever the last one left: a firewall rule, a scheduled task, a share, a
# value the previous run wrote. The cases are written against a machine that has
# just been built, so the run starts there. The store is deleted here and the
# first case boots without it; the kernel's own boot writers (RPC bindings,
# session 0, the firewall) rebuild what the machine needs, and nothing else.
printf '  %-34s ' "the store starts empty for the run"
if timeout "$CASE_TIMEOUT" python3 "$DRIVE" "$IMAGE" "del /sett.bin" \
        --then "del /sett.bak" --settle 1 >/dev/null 2>&1; then
    echo PASS
else
    echo "FAIL  (the store could not be cleared)"
    failures=$((failures + 1))
fi

# run_case NAME CMD EXPECT [THEN] [REJECT] [MEM_MB] [SMP] [CPU] [WAIT_S] [PROFILE]
#                     [MONITOR] [EXIT_WAIT] [KEYS] [WAIT_FOR] [AFTER]
# An empty EXPECT means "only check that nothing faulted" (useful for a
# graphics program that owns the screen and prints nothing).
#
# WAIT_S is how long the driver keeps looking for EXPECT after the command
# (its default is 6 seconds). A case that forks and execs a program sixteen
# times needs a real budget: it is not slow because anything is wrong, it is
# slow because it does the work, and a window that is too small reports "not
# found" for a program that is still running.
#
# EXPECT may name more than one string, separated by '|', and every one of them
# has to appear: a case that ends with `repair` can assert the delete's own
# verdict and the clean volume that follows it at once.
#
# KEYS is a comma-separated list of QEMU key names pressed after the shell
# command, and WAIT_FOR is a serial marker to wait for before pressing them (the
# desktop's own "up" marker, so a keystroke cannot land on a machine that is
# still starting).
#
# MONITOR is a raw QEMU monitor command run after the shell command, for the
# things a hand presses rather than types (system_powerdown). EXIT_WAIT is how
# long QEMU is given to terminate on its own: that is how a machine that powers
# itself off is asserted, since a powered-off guest has no screen to read.
#
# The default machine is the `p4` profile from tools/machine_profiles.py: a
# Pentium 4 with SSE2, a local APIC, 512 MB and AC'97. A case overrides the
# profile when it is about the machine rather than the guest: `p4-noapic` for
# the 8259 path, `--smp 2` for the I/O APIC path. A raw CPU model override is
# still there for a one-off, but a profile is the thing to reach for.
run_case() {
    local name="$1" cmd="$2" expect="$3" then="${4:-}" reject="${5:-CPU EXCEPTION}"
    if ! case_selected "$name"; then
        CASE_ARGS=()
        return 0
    fi
    local mem="${6:-}" smp="${7:-}" cpu="${8:-}" wait_s="${9:-}" profile="${10:-}"
    local monitor="${11:-}" exit_wait="${12:-}" keys="${13:-}" wait_for="${14:-}"
    local after="${15:-}"
    local args=("$IMAGE" "$cmd")
    # A case that expects the kernel to fault on purpose sets case_args in a
    # CASE_ARGS line just before it: a plain global would leak into the next
    # case and quietly disable its fault scan.
    local case_args=("${CASE_ARGS[@]:-}")
    CASE_ARGS=()
    if [ -n "${case_args[0]:-}" ]; then
        args+=("${case_args[@]}")
    fi
    # REJECT is a list too, and splitting it matters: passed whole, a list like
    # "CPU EXCEPTION|PAGE FAULT" is one needle that never appears in any
    # transcript, so the case stops rejecting anything at all - the fault check
    # included.
    local bad_j was_ifs
    was_ifs="$IFS"
    IFS='|'
    for bad_j in $reject; do
        [ -n "$bad_j" ] && args+=(--reject "$bad_j")
    done
    IFS="$was_ifs"
    if [ -n "$monitor" ]; then
        args+=(--monitor "$monitor")
    fi
    if [ -n "$exit_wait" ]; then
        args+=(--exit-wait "$exit_wait")
    fi
    if [ -n "$keys" ]; then
        args+=(--keys "$keys")
    fi
    if [ -n "$wait_for" ]; then
        args+=(--wait-for "$wait_for")
    fi
    if [ -n "$wait_s" ]; then
        args+=(--wait "$wait_s")
    fi
    if [ -n "$expect" ]; then
        # EXPECT may list more than one string, separated by '|'. Every one of
        # them has to appear, which lets a case assert the end of a chain (the
        # delete's own verdict) and the state it left (a clean volume) at once.
        local want was_ifs="$IFS"
        IFS='|'
        for want in $expect; do
            [ -n "$want" ] && args+=(--expect "$want")
        done
        IFS="$was_ifs"
    fi
    if [ -n "$then" ]; then
        args+=(--then "$then")
    fi
    if [ -n "$after" ]; then
        args+=(--after "$after")
    fi
    if [ -n "$mem" ]; then
        args+=(--mem "$mem")
    fi
    if [ -n "$smp" ]; then
        args+=(--smp "$smp")
    fi
    if [ -n "$cpu" ]; then
        args+=(--cpu "$cpu")
    fi
    if [ -n "$profile" ]; then
        args+=(--profile "$profile")
    fi
    # Two guests writing the same image at once is not a test result: a case
    # killed by the timeout used to leave its QEMU behind, and the next boot
    # then failed its disk writes. Say so instead of reporting a mystery.
    # Count by executable, not by substring: a shell that merely mentions
    # qemu-system in its arguments (a QEMU=... assignment, say) is not a guest,
    # and counting it made this warning cry wolf on every case.
    local stray
    stray="$(ps -eo args | awk '$1 ~ /qemu-system/ { n++ } END { print n + 0 }')"
    if [ "$stray" -gt 0 ]; then
        echo "  WARNING: $stray QEMU process(es) already running before \"$name\""
    fi
    printf '  %-34s ' "$name"
    # A failed case keeps what the machine actually said: without it a FAIL is
    # a line with no evidence behind it.
    local log
    log="$(mktemp)"
    # The driver's own words, kept apart from the guest's: an empty transcript
    # with no explanation is what a QEMU that never started looks like, and the
    # reason (a held disk lock, say) is on its stderr, not on COM1.
    # --wait is the driver's own budget for a slow expectation, and it is spent
    # after the boot. A case that asks for 90 seconds of patience cannot be run
    # under a 90-second timeout: the timeout fires first, the driver is killed
    # before it can write its transcript, and the case reports an empty file
    # instead of the expectation that never came.
    local case_timeout="$CASE_TIMEOUT"
    if [ -n "$wait_s" ]; then
        case_timeout=$((CASE_TIMEOUT + wait_s))
    fi
    if timeout "$case_timeout" python3 "$DRIVE" "${args[@]}" --out "$log" \
            >/dev/null 2>"$log.driver"; then
        echo "PASS"
        rm -f "$log" "$log.driver"
    else
        echo "FAIL  (output: $log)"
        if [ ! -s "$log" ] && [ -s "$log.driver" ]; then
            printf '  %-34s   the guest never spoke; driver said: %s\n' "" \
                "$(tail -1 "$log.driver")"
        fi
        # Hosted runners discard /tmp at job exit. Include the bounded tail
        # so a failed fault-injection case retains its actual diagnosis.
        if [ -s "$log" ]; then tail -80 "$log" >&2; fi
        if [ -s "$log.driver" ]; then tail -20 "$log.driver" >&2; fi
        failures=$((failures + 1))
    fi
    fsck_after_case "$name" "$log"
}

# fsck_after_case NAME LOG - with RUNTIME_FSCK=1, prove the volume survived.
# The case that damaged the filesystem is the useful answer, so this stops on
# the first one and keeps what that case printed.
fsck_after_case() {
    [ "${RUNTIME_FSCK:-0}" = "1" ] || return 0
    local name="$1" log="$2" out
    out="$(mktemp)"
    if python3 "$ROOT/tools/fsck_hbfs.py" "$IMAGE" >"$out" 2>&1; then
        rm -f "$out"
        return 0
    fi
    {
        echo "  ################################################################"
        echo "  # VOLUME DAMAGED AFTER CASE: $name"
        echo "  ################################################################"
        tail -12 "$out"
    } >&2
    cp "$log" /tmp/corrupting_case.log 2>/dev/null
    rm -f "$out"
    exit 3
}

# run_varying_case NAME CMD PATTERN RUNS
# Launches CMD RUNS times in one boot and requires the text matched by PATTERN
# (one match per launch, in launch order) to take at least two different
# values. This is how an address that is supposed to be randomised gets tested:
# a single run cannot show the difference.
# case_selected NAME - false when RUNTIME_ONLY is set and NAME does not match.
# Every case runner asks, so a narrowed run really is narrow.
case_selected() {
    [ -z "${RUNTIME_ONLY:-}" ] && return 0
    printf '%s' "$1" | grep -Eq "$RUNTIME_ONLY"
}

run_varying_case() {
    local name="$1" cmd="$2" pattern="$3" runs="${4:-4}"
    case_selected "$name" || return 0
    local out i
    out="$(mktemp)"
    local args=("$IMAGE" "$cmd" --reject "CPU EXCEPTION")
    for ((i = 1; i < runs; i++)); do
        args+=(--then "$cmd")
    done
    args+=(--out "$out")
    printf '  %-34s ' "$name"
    if ! timeout $((CASE_TIMEOUT * 2)) python3 "$DRIVE" "${args[@]}" >/dev/null 2>&1; then
        echo "FAIL"
        failures=$((failures + 1))
    else
        local -a seen
        mapfile -t seen < <(grep -o "$pattern" "$out" | sort -u)
        if [ "${#seen[@]}" -ge 2 ]; then
            echo "PASS"
        else
            echo "FAIL  (every launch used the same address)"
            failures=$((failures + 1))
        fi
    fi
    fsck_after_case "$name" "$out"
    rm -f "$out"
}

# run_max_case NAME CMD MAXSPEC SETTLE [EXPECT]
# A case whose failure mode is a surplus instead of an absence. MAXSPEC is
# TEXT:N - the string may appear at most N times - and SETTLE is how long the
# machine is left alone after the commands, so what it does while nobody types
# is part of the evidence.
run_max_case() {
    local name="$1" cmd="$2" maxspec="$3" settle="$4" expect="${5:-}"
    case_selected "$name" || return 0
    local args=("$IMAGE" "$cmd" --reject "CPU EXCEPTION" --max "$maxspec"
                --settle "$settle")
    if [ -n "$expect" ]; then
        args+=(--expect "$expect")
    fi
    local log
    log="$(mktemp)"
    printf '  %-34s ' "$name"
    if timeout $((CASE_TIMEOUT + ${settle%.*})) python3 "$DRIVE" "${args[@]}" \
            --out "$log" >/dev/null 2>"$log.driver"; then
        echo "PASS"
        rm -f "$log" "$log.driver"
    else
        echo "FAIL  (output: $log)"
        if [ ! -s "$log" ] && [ -s "$log.driver" ]; then
            printf '  %-34s   the guest never spoke; driver said: %s\n' "" \
                "$(tail -1 "$log.driver")"
        fi
        failures=$((failures + 1))
    fi
    fsck_after_case "$name" "$log"
}

echo "  runtime tests: $(basename "$IMAGE"), ${CASE_TIMEOUT}s per case"

run_case "flat binary runs"          "hello"                 "Hello, World!"
run_case "time syscalls"             "time_test"             "TIME_OK"
run_case "syscall validation suite"  "syscall_test arg"      "SYSCALL_OK"
# Every syscall that takes a caller pointer must reject an address no task
# maps instead of dereferencing it in ring 0: a supervisor fault restarts the
# shell and takes every task with it.
run_case "syscalls reject bad pointers" "badptr_test"         "BADPTR_OK"          "" "CPU EXCEPTION|PAGE FAULT|BADPTR_FAIL"
run_case "fork + exec + waitpid"     "timeout 2 hello"       "Hello, World!"
run_case "execve argv passing"       "argv_test alpha"       "EXECVE_OK"          "" "CPU EXCEPTION|EXECVE_FAIL"
run_case "VFS files + procfs"        "vfstest"               "All tests PASSED"   "" "CPU EXCEPTION|PAGE FAULT"
run_case "unified fd (socket+file)"  "sockfd_test"           "SOCKFD_OK"          "" "CPU EXCEPTION|SOCKFD_FAIL"
run_case "per-task fd views"         "fd_isolate_test"       "FDS_ISOLATED"       "" "CPU EXCEPTION|FDS_FAIL"
run_case "signal delivery + pgid"    "sigterm_test"          "SIGTERM_OK"         "" "CPU EXCEPTION|SIGTERM_FAIL"
run_case "handler returns + resumes" "sigret_test"           "SIGRET_OK"          "" "CPU EXCEPTION|SIGRET_FAIL"
run_case "foreground pgroup + tty"   "pgrp_test"             "PGRP_OK"            "" "CPU EXCEPTION|PGRP_FAIL"
run_case "copy-on-write fork"        "cow_test"              "COW_OK"             "" "CPU EXCEPTION|COW_FAIL|PAGE FAULT"
# The x87 stack is per-CPU, so two tasks doing floating point only agree on
# their own values if the scheduler saves and restores it. Both tasks check
# that the number they pushed is the number they pop back after 64 switches.
run_case "x87 state per task"         "fpu_test"              "FPU_OK"             "" "CPU EXCEPTION|FPU_FAIL"
# The save/restore itself, proved before any task exists: two distinct x87+SSE
# states are saved, the live registers disturbed, and each loaded back and
# required byte for byte. Runs on the default machine, which is a Pentium 4 and
# therefore has FXSR; a machine without it would not have booted at all.
run_case "x87+SSE image round trip"   "fpu"                   "FPU_SELFTEST_OK"    "" "CPU EXCEPTION|FPU_SELFTEST_FAIL|FPU_SELFTEST_SKIP"
# SSE state is per-task too, and is saved in the same slot with
# fxsave/fxrstor: the same two-task test as fpu_test, with XMM registers.
run_case "SSE state per task"         "sse_test"              "SSE_OK"             "" "CPU EXCEPTION|SSE_FAIL|SSE_SKIP"
# M0's C exit criterion, kernel half: the module is linked into the image at a
# fixed address, its header is checked, its init is handed the host table, and
# it verifies the freestanding runtime and the C-to-assembly call.
run_case "C kernel module"            "cmod"                  "CMOD_OK"            "" "CPU EXCEPTION|CMOD_FAIL|CMOD_ABSENT"
# M0's C exit criterion, user half: a program built by the host C compiler
# (not tcc), linked at the same 0x00500000 as every other program, using the
# same runtime in ring 3.
run_case "C user program"             "cprog"                 "C_PROG_OK"          "" "CPU EXCEPTION|C_PROG_FAIL"
# M5's runtime: the start-up calls main and returns its status, printf renders
# every conversion its format asks for, and the heap allocates, frees out of
# order and reuses. The program checks twenty things and prints CRTDEMO_OK only
# when all of them hold; the formatted line is asserted here as well, so a
# formatter that quietly changes an output fails the case rather than the
# program.
# The 2048 game's rules - pairs merge once, a gap does not block, a packed row
# does not move, every direction reuses one slide - checked in the guest.
run_case "2048 game rules"           "2048 --selftest"       "G2048_OK" \
    "" "CPU EXCEPTION|G2048_FAIL|  FAIL  "
run_case "HB PILOT portable runtime" "pilot --selftest" "PILOT_OK" "" "CPU EXCEPTION|PILOT_FAIL"
run_case "TesseraGrid native engine" "tessera --selftest" "TESSERA_OK" "" "CPU EXCEPTION"
run_case "C runtime: printf, heap and start-up" \
    $'crtdemo' \
    "CRT: printf -42 4000000000 deadbeef BEEF str z % [   42][42   ][00042]|CRT: heap|grown past a page|CRTDEMO_OK" \
    "" "CPU EXCEPTION|CRTDEMO_FAIL"
# ABI.md section 8: UTF-16 at the boundary, UTF-8 underneath. The program
# prints accented Latin, Greek, box drawing and an arrow, then converts
# between the two encodings - including a surrogate pair, a lone surrogate and
# a truncated buffer - and prints UNICODE_OK only when every conversion holds.
run_case "Unicode: UTF-8 rendered, UTF-16 converted" \
    $'unicodedemo' \
    "UNICODE_OK|café naïve Über|αβγ π ΣΩ" \
    "" "CPU EXCEPTION|UNICODE_FAIL"
# M5's exit criterion, as one program and one image: two source files, an
# import from mvlib.hbl that the call below proves by arithmetic, the Sett and
# Chronicle reached through QueryInterface-shaped objects rather than syscall
# numbers, a configuration value that survives the run, and Unicode text on the
# console. "sum=7" is the shared library's answer: a program that only claimed
# the import would print sum=0.
run_case "M5 exit criterion: the application" \
    $'mvapp' \
    "MVAPP_OK runs=|sum=7" \
    "" "CPU EXCEPTION|MVAPP_FAIL|fault|not found"
# The locale, collation and time-zone contract POSIX.md states: one locale, byte
# order, and an offset from the Sett that localtime applies and strftime names.
run_case "locale, collation and the time zone" \
    $'localetest' \
    "LOCALE_OK" \
    "" "CPU EXCEPTION|LOCALE_FAIL|fault"
# The rest of what a thread can be told: detach (its join fails because nothing
# was kept), priorities (the call reports the value it replaced), and cancel (a
# request the thread observes at a cancellation point, so a joiner collects
# CANCELED rather than a number nobody chose).
run_case "thread detach, priority and cancel" \
    $'threadmore' \
    "THREAD_MORE_OK" \
    "" "CPU EXCEPTION|THREAD_MORE_FAIL|fault"
# A C payload wrapped as an HBX image, importing mv_add from mvlib.hbl and
# calling it through the import slot the loader patches: the SDK's link step
# (tools/hbbuild.py) and the shared-library path, together, from C.
# M5's other half of "built with the SDK and the in-OS toolchain": tcc, running
# inside the machine, compiles a C source to a flat binary and the shell runs
# what it wrote. A compiler whose output nobody executes proves nothing, so the
# case requires the program's own output line.
run_case "in-OS toolchain: compile and run" \
    $'source /samples/tcc_build.bat' \
    "TCC_BUILD_OK" \
    "" "CPU EXCEPTION|PAGE FAULT|Compile error"
# The documented one-argument form: tcc <source.c> compiles to <source>.bin and
# runs it in place, so the output and the return to the shell are both proved.
run_case "in-OS toolchain: tcc compiles and runs" \
    $'tcc /samples/hello.c' \
    "Success! Output:|Running...|Hello, World!" \
    "" "CPU EXCEPTION|PAGE FAULT|Usage:|Error:"
# mkprog -c writes a C starter for that loop; editing it and running tcc runs
# the generated program end to end. The generated text is also asserted.
run_case "in-OS toolchain: mkprog -c then tcc" \
    $'mkprog -c mkdemo' \
    "wrote mkdemo.c|Hello from mkdemo!" \
    "tcc mkdemo.c" \
    "CPU EXCEPTION|PAGE FAULT|Usage:|Error:|Compile error"
# The instruction encoder prints its byte(s) and must return to the shell; it
# used to call math_int_to_str with a stale EDI and die on the size suffix.
run_case "in-OS toolchain: asm single instruction" \
    $'asm nop' \
    "=> 90" \
    "" "CPU EXCEPTION|task killed|PAGE FAULT"
run_case "C program imports from a shared library" \
    $'mvprobe' \
    "MVPROBE_OK" \
    "" "CPU EXCEPTION|MVPROBE_FAIL|not found"
# M5's threading: SYS_CLONE makes a second task in the calling process, and the
# C library's mv_thread_create/mv_thread_join turn it into a function call. Four
# threads run at once and share the heap, the globals and the pid while each has
# its own stack; a thread that exits itself still reports its status; and 64
# threads are created and joined one at a time, which is more than there are
# mapping records (32) unless each exit gives its own back. A separate
# 160-round fixture crosses the 128 task-slot boundary.
run_case "threads: one process, many stacks" \
    $'threadtest' \
    "THREAD_OK" \
    "" "CPU EXCEPTION|THREAD_FAIL|PAGE FAULT"
# 160 sequential creations exceed the 128 task slots without restarting.
run_case "thread slots: blocked join reaps exit" \
    "thread_reap_test" "THREAD_REAP_JOIN_OK" \
    "" "CPU EXCEPTION|THREAD_REAP_FAIL|PAGE FAULT" "" "" "" 90
run_case "thread slots: detached clone recycles" \
    "thread_reap_test d" "THREAD_REAP_DETACH_OK" \
    "" "CPU EXCEPTION|THREAD_REAP_FAIL|PAGE FAULT" "" "" "" 90
run_case "waitpid: invalid self and stale PIDs return errors" \
    "waitpid_invalid_test" "WAITPID_INVALID_OK" \
    "" "CPU EXCEPTION|WAITPID_INVALID_FAIL|PAGE FAULT" "" "" "" 30
# The ELF side of the tree: the same runtime and the same link address as every
# flat program, but left as an ELF32 executable. The loader reads the program
# headers and copies each PT_LOAD segment to the address in its own header, so
# an ELF image carries its own entry point and its own .bss. elfinfo reads a
# file back and describes the container it arrived in, which also exercises a
# whole-file read of something larger than one block.
run_case "ELF32 program: header, segments, entry" \
    $'elfinfo' \
    "ELF32|EXEC (fixed address)|i386|entry    0x00500000|LOAD r-x|ELFINFO_OK" \
    "" "CPU EXCEPTION|ELFINFO_FAIL|not an ELF image"
# A file read, counted: lines, words and bytes of two files in a subdirectory.
# Both byte counts are stable because both files are text the image always
# carries; a read that resolves paths is the point - the first version of this
# reached SYS_FREAD through a door that lost the current directory and returned
# zeros, which a count of 0 for each file would have shown as a pass.
# Derive the exact expected counts from the immutable host-side source
# used by populate.py; never infer them from the guest's reported counts.
wc_expected="$(cd "$ROOT" && python3 - <<'PYWC'
from populate import TEXT_FILES
rows = []
for name in ("readme.txt", "notes.txt"):
    data = TEXT_FILES[name].encode("ascii")
    rows.append((data.count(b"\n"), len(data.split()), len(data)))
total = tuple(sum(row[i] for row in rows) for i in range(3))
print("|".join(f"{a:>7} {b:>7} {c:>7}".lstrip() + suffix
               for (a, b, c), suffix in zip(rows + [total], ("", "", " total"))))
PYWC
)" || fail "cannot calculate expected document counts"
run_case "ELF32 program: files counted" \
    $'elfwc /docs/readme.txt /docs/notes.txt' \
    "$wc_expected" \
    "" "CPU EXCEPTION|elfwc:"
# And the same file printed, numbered: getopt, argv, and a read loop over
# something bigger than the buffer it reads in.
run_case "ELF32 program: a file printed, numbered" \
    $'elfcat -n /docs/notes.txt' \
    "     1  Mellivora OS Developer Notes|     2  ====" \
    "" "CPU EXCEPTION|elfcat:"
# The display engine, proved rather than assumed. Every pixel format the engine
# claims - 32, 24, 16 and 8 bpp - is drawn into a scratch page with a fill, a
# rectangle, a colour-keyed blit, a clip rectangle, a gamma ramp and a line, and
# the pixels are read back and compared. The adapter's own mode is not touched,
# which is the only way to test a format the machine is not currently in.
run_case "display engine: every pixel format" \
    $'gfx' \
    "GFX_SELFTEST_OK" \
    "" "CPU EXCEPTION|GFX_SELFTEST_FAIL"
# HB Prism: the client ABI answers honestly and refuses every call that needs a
# session while none is active; invalid modes fail closed without touching VBE.
run_case "HB Prism: ABI and no-session refusal" \
    $'prism_test' \
    "PRISM_ABI_OK|PRISM_SELFTEST_OK" \
    "" "CPU EXCEPTION|PRISM_SELFTEST_FAIL"
# The explicit entry point: startprism enters the bundled local session, ESC
# returns to HB Lair (text mode restored), and the next command runs normally.
run_case "HB Prism: startprism exits to HB Lair" \
    $'startprism' \
    "[prism] up abi=1|[prism] exit|LAIR_AFTER_PRISM" \
    "" "CPU EXCEPTION|\[prism\] error|START FAILED" \
    "" "" "" 15 "" "" "" "esc" "[prism] up" "echo LAIR_AFTER_PRISM"
# A second process uses the ABI while the host owns the session: it cannot
# destroy the host's window, creates and paints its own, reads its metadata
# back, and is cleaned up when the session ends.
run_case "HB Prism: client window and ownership" \
    $'prism_test --client &' \
    "[prism] up abi=1|PRISM_CLIENT_OK|PRISM_CLIENT_DONE|[prism] exit|LAIR_AFTER_PRISM" \
    "startprism" \
    "CPU EXCEPTION|\[prism\] error|PRISM_CLIENT_FAIL" \
    "" "" "" 25 "" "" "" "esc" "PRISM_CLIENT_OK" "echo LAIR_AFTER_PRISM"
# A killed host (Ctrl+C) must not leave the machine in VBE or leak windows:
# the task-exit hook tears the session down and HB Lair resumes in text mode.
run_case "HB Prism: Ctrl+C restores HB Lair" \
    $'startprism' \
    "[prism] up abi=1|LAIR_AFTER_ABORT" \
    "" "CPU EXCEPTION|\[prism\] error" \
    "" "" "" 15 "" "" "" "ctrl-c" "[prism] up" "echo LAIR_AFTER_ABORT"
# The C library's gate: the string and memory functions at their edges, the
# conversions refusing what they cannot convert, a stable qsort, bsearch, the
# formatter's flags and precision, and a stream that writes a file and reads it
# back - absolute path and all, which no HBFS call could resolve until this wave.
run_case "the C library: strings, sorting, streams" \
    $'libctest' \
    "LIBC_OK" \
    "" "CPU EXCEPTION|LIBC_FAIL|PAGE FAULT"
# docs/POSIX.md's gate: a program built against c/include/'s POSIX headers and
# nothing else - no <mv/...> include at all - opens, writes, seeks, stats,
# duplicates and unlinks a file, forks, waits for the child and reads its exit
# status, and gets errno, getpid, signal, setlocale and ctype right. It prints
# POSIX_FAIL and names the step that did not hold, so a failure says what broke
# rather than that something did.
run_case "POSIX surface: calls by their POSIX names" \
    $'posixtest' \
    "POSIX_OK" \
    "" "CPU EXCEPTION|POSIX_FAIL"
# The stored mode has to deny, not decorate: root passes, the owner is held
# to the owner bits, and a stranger to the world bits.
run_case "permissions deny"           "perm_test"             "PERM_OK"            "" "CPU EXCEPTION|PERM_FAIL"
# M1's gate: an unprivileged program tries to read, write, remove, chmod and
# chown what is not its own, and passes a kernel address where a user pointer
# belongs. Every attempt must be refused, and two things it may do must still
# work - the shell runs the next case, so the machine also has to survive.
run_case "hostile program is refused" "hostile_test"          "HOSTILE_OK"         "" "CPU EXCEPTION|HOSTILE_FAIL"
# M1's object manager, first contact: a named event is created, reopened by
# name, signalled through one handle and waited on through the other.
run_case "object manager responds"  "osmoke"    "OSMOKE_OK"  "" "CPU EXCEPTION|OSMOKE_FAIL"
# M1's object conformance: rights never amplify, a stale handle and a forged
# handle are refused, the counters come back, and another session's namespace
# and a SYSTEM-integrity directory refuse a write from an ordinary user.
run_case "object model conformance" "object_test" "OBJECT_OK" "" "CPU EXCEPTION|OBJECT_FAIL"
# M1's waiting primitive: poll versus block, WaitAny by index, WaitAll, an
# auto-reset signal consumed by one waiter, and the 64-handle limit.
run_case "wait sets"                "wait_test"   "WAIT_OK"  "" "CPU EXCEPTION|WAIT_FAIL"
# The waiting primitive across tasks: in one direction the child waits and the
# parent signals, in the other the parent waits and the child signals. The child
# finds the object by name because a fork starts with an empty handle table, so
# this also proves the namespace is shared rather than per process.
run_case "cross-task wake, both ways" "crosswait_test"    "XWAIT_OK"           "" "CPU EXCEPTION|XWAIT_FAIL|PAGE FAULT" "" "" "" 15
# An open file is a typed object, not only a descriptor: SYS_OPEN papers over
# the object model exactly as OBJECTS.md §2 describes, and the counts prove the
# object is created, named after its path and released on close.
run_case "an open file is an object" "fileobj_test"        "FILEOBJ_OK"         "" "CPU EXCEPTION|FILEOBJ_FAIL"
# Quotas: creating objects in a loop stops at the ceiling instead of starving
# the slab, a close returns the charge, and the live count comes back.
run_case "object quota is enforced"  "objquota_test"       "QUOTA_OK"           "" "CPU EXCEPTION|QUOTA_FAIL" "" "" "" 150
# The two commands the object manager's spec names. Both read counters the
# kernel already keeps: `objects` the per-type live/peak counts plus the
# per-process ceiling, `handles` the per-task handle count.
run_case "objects command reports the table" "objects"   "quota 256 per process" "" "CPU EXCEPTION|Unknown command"
run_case "handles command reports totals"    "handles"   "Handles per task:"     "" "CPU EXCEPTION|Unknown command"
# A handle carries its own rights: a read-only handle cannot write back, a
# write-only one cannot be read, even as root where the mode allows both.
run_case "handle rights are enforced" "handle_test"           "HANDLE_OK"          "" "CPU EXCEPTION|HANDLE_FAIL"
# Adding a name is a write to the directory: a user who owns a directory may
# not add to it once its write bit is clear, and may not rename or truncate a
# file of somebody else's that sits inside it.
run_case "directory rights are enforced" "dirperm_test"        "DIRPERM_OK"         "" "CPU EXCEPTION|DIRPERM_FAIL"
# A bare name that is a program runs it; one that is a directory enters it.
# The trailing space matters: the tool anchors its expectation after the echoed
# command, and the prompt repeats the directory name.
run_case "folder name enters it"      "docs "                 "Lair:/docs>"        "" "Unknown command|CPU EXCEPTION|fault"
run_case "folder name enters it (module)" "apps "             "Lair:/apps>"     "" "Unknown command|CPU EXCEPTION|fault"
run_case "unknown name still errors"  "nosuchthing"           "Type 'help'"        "" "CPU EXCEPTION"
# M2 starts with the machine describing itself: the RSDP is found, the
# RSDT/XSDT walked, and the MADT read for the CPU and APIC inventory.
run_case "ACPI tables are read"       "acpi"                  "ACPI: MADT at 0x"   "" "CPU EXCEPTION|no RSDP"
# The FADT is the machine's own description of how to stop: the power blocks,
# the interrupt the SCI arrives on, and the S5 encoding read out of the DSDT.
# A machine that reports an S5 type of "not in the DSDT" cannot be powered off.
run_case "ACPI describes the power hardware" "acpi" "ACPI: S5 sleep type: 0" "" "CPU EXCEPTION|ACPI: power: the FADT|not in the DSDT"
# Soft-off: the shell's shutdown has to make the *machine* go away, not halt
# the CPU. QEMU exiting is the assertion - a guest that powers down takes the
# monitor socket with it.
run_case "shutdown powers the machine off" "shutdown" "" "" "CPU EXCEPTION" "" "" "" "" "" "" 25
# The power button is a fixed ACPI event on the SCI: the monitor presses the
# same button a hand would, and the machine has to notice and shut down.
run_case "the power button shuts down" "help" "POWER: button pressed" "" "CPU EXCEPTION" "" "" "" "" "" "system_powerdown" 25
# Quotas: the ledger is derived from the tree at mount, a write past the
# ceiling is refused, and raising the ceiling lets it through. The numbers come
# from the image, so the cases use the extreme (a ceiling of one block) rather
# than reciting a figure that changes whenever a program is added.
run_case "the quota ledger is derived from the tree" "quota" "QUOTA_OK" "" "CPU EXCEPTION"
# Root is deliberately exempt from quotas (every shipped file is uid 0, so the
# first write by the shell would otherwise cross the default ceiling), so a
# ceiling can only be proved where it applies: in a task that has dropped to an
# ordinary uid. quota_limit_test does that, and requires both directions - a
# three-block write refused at a one-block ceiling, and a one-block write
# accepted at the same ceiling, so the refusal is the ceiling and not a broken
# directory.
run_case "a quota refuses a write at the ceiling" \
    $'quota rebuild\nquota set 2200 1\nquota_limit_test' \
    "QUOTA_LIMIT_OK" "" "CPU EXCEPTION|QUOTA_LIMIT_FAIL"
run_case "a ceiling is set by account name" \
    $'account del q2\naccount add q2 qpw\nquota set q2 77\naccount del q2' \
    "limited to 77 blocks" "" "CPU EXCEPTION|quota: no such account"
run_case "the ledger rebuilds on demand" "quota rebuild" "ledger rebuilt" "" "CPU EXCEPTION"
# The rebuild has to read the directory a subdirectory entry names: its block
# number times the eight sectors in a block, plus the data area's start. Adding
# the start to the block number instead reads file data as 288-byte entries, and
# on a volume with a few hundred files the ledger came out claiming sixteen
# users and billions of blocks - with the shell's own writes refused. One user,
# and a write that works, is what proves the walk landed on directories.
run_case "the quota walk reads directories, not file data" \
    $'quota rebuild\nquota\ntouch /qprobe.txt' \
    "ledger rebuilt|0 blocks,|Saved." "" "CPU EXCEPTION" "" "" "" 30
# The volume manager reads the partition table instead of assuming where the
# filesystem starts, and probes the volume it finds for a superblock.
run_case "the volume manager reads the table" "volumes" "Volumes: 1  table: MBR" "" "CPU EXCEPTION"
run_case "a volume reports its filesystem" "volumes" "HBFS at +8481" "" "CPU EXCEPTION|no filesystem"
# The driver model: every driver registered, bound to the device it serves, and
# the ones this machine does not have reported as absent rather than silent.
run_case "the driver model binds the machine" "drivers" "11 bound, 0 conflicts" "" "CPU EXCEPTION"
run_case "a driver names its device" "drivers" "rtl8139     bound pci" "" "CPU EXCEPTION"
# The boot log keeps what the boot path said, in order, with the processor.
run_case "the boot log records the stages" "bootlog" "drv ata: bound" "" "CPU EXCEPTION"
# The ring holds more than a screen. `bootlog` says each line on the screen and
# on COM1, so the early records are readable from outside the guest even though
# the screen has scrolled past them.
run_case "the boot log has the early phases" "bootlog" "cpu0 I drv serial: bound" "" "CPU EXCEPTION"
# Chronicle is the same ring asked a narrower question: a source and a
# severity floor, with the retention counters said out loud.
run_case "the chronicle filters by source" \
    "chronicle -s hbfs" "overwritten by age" "" "CPU EXCEPTION|is not a Sett"
run_case "the chronicle filters by severity" \
    "chronicle -l i" "cpu0 core I core:" "" "CPU EXCEPTION"
run_case "the chronicle refuses an unknown flag" \
    "chronicle -l z" "[-s SOURCE]" "" "CPU EXCEPTION"
# The desktop reaches the same power paths: Ctrl+Esc, six items down to "Shut
# Down...", Enter. The dialog is a window like any other, so opening it is
# visible and cancelling it leaves the machine running.
# ...and Enter on its default button powers the machine off, which is asserted
# by QEMU itself going away.
# ...and the count is the firmware's: the same image on a 2-CPU machine must
# report 2. The assertion is on the command's output rather than the boot line:
# an expectation is matched after the echoed command, and the boot line is
# printed before it.
run_case "ACPI counts the CPUs"       "acpi"                  "ACPI: CPUs: 2"      "" "CPU EXCEPTION|ACPI: CPUs: 1" "" 2
# A part with no local APIC keeps the 8259 in charge and the PIT on the tick:
# the firmware described an APIC the CPU does not have, and the probe is what
# decides. This used to be the default 486; now that the kernel refuses a 486,
# the 8259 path is reached through the p4-noapic profile, which is the same
# Pentium 4 with APIC removed from CPUID.
run_case "no APIC means the 8259"     "acpi"                  "8259 (no usable local APIC)" "" "CPU EXCEPTION|I/O APIC\\|no RSDP" "" "" "" "" p4-noapic
# With a local APIC the tick moves to its timer, measured against the PIT
# because nothing states the APIC timer's frequency.
run_case "tick moves to the APIC timer" "acpi"                "tick clock: local APIC timer" "" "CPU EXCEPTION|tick clock: PIT" "" 2
# ...and it really ticks: this program sleeps on tick counts and waits for
# children, so a clock that does not fire would hang here.
run_case "SMP machine sleeps on its timer" "hostile_test"      "HOSTILE_OK"         "" "CPU EXCEPTION|HOSTILE_FAIL" "" 2
# The interrupt controller follows the hardware, not the table: this CPU has a
# local APIC, so the 8259s are masked and the I/O APIC routes every line.
run_case "APIC is used when the CPU has one" "acpi"           "ACPI: interrupts: I/O APIC" "" "CPU EXCEPTION|8259 (no" "" 2
# ...and that is what makes an SMP machine usable: before this, a machine with
# two CPUs received no interrupts at all, so nothing typed was ever read.
run_case "SMP machine takes input"    "handle_test"           "HANDLE_OK"          "" "CPU EXCEPTION|HANDLE_FAIL" "" 2
# The lock-order gate refuses an inversion. It runs at boot, and again here on
# demand, so the gate itself is a thing that can be tested rather than trusted.
run_case "lock order is enforced"     "locks"                 "LOCK_SELFTEST_OK"   "" "CPU EXCEPTION|LOCK_SELFTEST_FAIL" "" 2
# All of them, not just the second: every processor the firmware describes is
# woken with INIT-SIPI-SIPI and must check in.
run_case "every described CPU comes online" "acpi"             "processors online: 4 of 4" "" "CPU EXCEPTION|online: 3 of|online: 2 of" "" 4
# Line routing, not just the tick: the network stack's interrupts arrive
# through an I/O APIC entry programmed level-triggered active-low.
run_case "SMP machine serves network" "dhcp"                  "ANSWER SECTION"     "dig example.com" "CPU EXCEPTION" "" 2
# Journal-heavy work takes seconds, and the harness starts its clock 1.5 s
# after typing: a 6 s default made these two cases fail on jitter alone.
run_case "HBFS metadata writes"      "fs_meta_test"          "FS_META_OK"         "" "CPU EXCEPTION|FS_META_FAIL" "" "" "" 30
run_case "HBFS metadata churn"       "fs_mkdir_test"         "CRASH_LOOP_OK"      "" "CPU EXCEPTION|CRASH_LOOP_FAIL" "" "" "" 30
# A path is a name plus a place. `touch /dir/name` must land in /dir - taking
# the whole string as the name once created entries nothing could look up.
run_case "touch writes into a path"  "mkdir /pt_paths"       "Saved."             "touch /pt_paths/a.txt" "CPU EXCEPTION|No such dir"
run_case "ls takes a path"           "ls /pt_paths"          "a.txt"               "" "CPU EXCEPTION|No such dir"
run_case "del takes a path and keeps flags" "touch /pt_paths/a.txt" "deleted: a.txt" "del -v /pt_paths/a.txt" "CPU EXCEPTION|No such dir"
# Virtual directories have no blocks behind them; acting on an entry there has
# to be refused, and the refusal must not disturb the mounted volume's cache.
run_case "virtual dirs refuse writes" "mkdir /tmp/nope"      "Virtual dirs are read-only" "" "CPU EXCEPTION"
run_case "exec from a virtual dir fails cleanly" "cp /bin/hello /tmp/hello" "Executing" "/tmp/hello" "CPU EXCEPTION|PAGE FAULT|directory read failed"
run_case "a refused path leaves the volume intact" "del /tmp/*.log" "Virtual dirs are read-only" "ls /pt_paths" "CPU EXCEPTION|No such dir"
run_case "del takes a plain path"    "touch /pt_paths/b.txt"  "Deleted."           "del /pt_paths/b.txt" "CPU EXCEPTION|No such dir"
# The volume cipher's fixture: three whole 4 KiB blocks written in one call,
# which is the one request shape the block layer hands to the transform. It
# stays a plain-volume case because `crypt format` destroys the volume it is
# given; the encrypted half is its own gate (`make check-crypt`, on a copy).
run_case "a multi-block file round-trips" "del cryptfile.bin" "CRYPT_CREATED_OK" "crypt_test" "CPU EXCEPTION|CRYPT_FAIL"
# An ACL, where a file has one, decides instead of the mode word: a named user
# writes a 0600 file, the mask narrows that grant, the owner is held to their
# own ACE, and root still passes. Self-cleaning: it deletes its fixture.
run_case "access control list conformance" "acl_test"          "ACL_OK"             "" "CPU EXCEPTION|ACL_FAIL" "" "" "" 30
run_case "acl command reports its usage"   "acl"               "acl show <f>"    "" "CPU EXCEPTION"
# The Sett (M4, CONFIG.md): keys and typed values, the save/load file, and the
# environment view that conformance item 6 names. Newlines inside the command
# are typed one line at a time by the driver, so a case can drive a sequence.
run_case "the Sett stores and returns typed values" \
    $'sett set \\Registry\\Machine\\Gate Keep str kept across commands\nsett set \\Registry\\Machine\\Gate Num u32 4242\nsett set \\Registry\\Machine\\Gate Blob bin DEADBEEF\nsett get \\Registry\\Machine\\Gate Keep' \
    "= kept across commands" "" "CPU EXCEPTION|no such|tree is full|bad value"
run_case "the Sett keeps the tree across save and load" \
    $'sett set \\Registry\\Machine\\Gate Saved str round trip\nsett save\nsett load\nsett get \\Registry\\Machine\\Gate Saved' \
    "= round trip" "" "CPU EXCEPTION|no such|no /sett|not a Sett image|could not write"
run_case "the Sett bridges the environment both ways" \
    $'sett env import\nsett get \\Registry\\Machine\\Environment PATH\nset SETTGATE=before\nsett set \\Registry\\Machine\\Environment SETTGATE str after\nsett env apply\nset' \
    "SETTGATE=after" "" "CPU EXCEPTION|no such|tree is full"
# M4, CONFIG.md section 10 item 1, the ordinary path: a change made outside a
# transaction has to be on the volume. The pair below straddles a reboot -- the
# second case is the judge, and it must run after the first. Before the write
# hook existed, the stored value read back correctly in the boot that set it and
# came back as the previous one after a restart: the store said "stored" and the
# reboot disagreed. No single-boot case can see that.
run_case "the Sett writes a change made outside a transaction" \
    $'sett set \\Registry\\Machine\\Persist Sticky str survived' \
    "sett: stored" "" "CPU EXCEPTION|could not write|tree is full"
run_case "the Sett change survives the reboot that followed it" \
    "sett get \\Registry\\Machine\\Persist Sticky" \
    "= survived" "" "CPU EXCEPTION|no such|not set|missing"
# M4, CONFIG.md section 3: a transaction is all or nothing. The abort case sets
# a value inside the transaction over one that already exists and then asks for
# it after the abort: the store has to be wholly old, not partly new. (The key
# cannot have come from anywhere else - the case before it never writes `Txn`.)
# CONFIG.md section 3: a value that outgrows its slot is moved within the arena.
# The compaction that runs on save used to copy in slot order, so a moved value
# could overwrite the source of the value that comes after it and the neighbour
# came back holding the grown value's tail.
run_case "a grown value leaves its neighbour whole" \
    $'sett set \\Registry\\Machine\\Grow A str xxxxx\nsett set \\Registry\\Machine\\Grow B str yyyyy\nsett set \\Registry\\Machine\\Grow A str averylongvaluehere\nsett save\nsett get \\Registry\\Machine\\Grow B' \
    "= yyyyy" "" "CPU EXCEPTION|no such"
run_case "the Sett aborts a transaction whole" \
    $'sett set \\Registry\\Machine\\Txn A u32 7\nsett begin\nsett set \\Registry\\Machine\\Txn A u32 1\nsett abort\nsett get \\Registry\\Machine\\Txn A' \
    "= 7" "" "CPU EXCEPTION|tree is full|no such"
run_case "the Sett commits a transaction once" \
    $'sett begin\nsett set \\Registry\\Machine\\Txn B u32 2\nsett commit\nsett gen' \
    "committed" "" "CPU EXCEPTION|tree is full|no transaction"
# Section 7: the last-known-good generation. Every write is a generation now,
# a `sett set` included, so the rollback returns the state before the most
# recent one - K=1, not the K=2 that is live when the command runs. The explicit
# save is what makes the K=1 image the one in /sett.bak.
run_case "the Sett rolls back a bad generation" \
    $'sett set \\Registry\\Machine\\Rb K u32 1\nsett save\nsett set \\Registry\\Machine\\Rb K u32 2\nsett rollback\nsett get \\Registry\\Machine\\Rb K' \
    "= 1" "" "CPU EXCEPTION|no last-known-good|no such"
# Section 8: a SECRET is held by the credential store, and reading it back is an
# audit record rather than a value.
run_case "a SECRET is never read back" \
    $'sett set \\Registry\\Machine\\Sec S secret 000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F\nsett get \\Registry\\Machine\\Sec S\nchronicle -s sett' \
    "a SECRET value was read back" "" "CPU EXCEPTION|tree is full"
# Section 5: a hive carries a subtree to its own file and merges it back.
run_case "a hive holds a subtree" \
    $'sett set \\Registry\\User\\Hive K str v\nsett hive save \\Registry\\User\\Hive hive.hiv\nsett delkey \\Registry\\User\\Hive\nsett hive load hive.hiv\nsett get \\Registry\\User\\Hive K' \
    "= v" "" "CPU EXCEPTION|the hive file was refused"
# Section 10 item 5: a hive whose bin is damaged is refused by name and offset,
# and the last known good generation beside it is loaded instead. Two saves put
# the first generation in hive.hiv.bak; hivepoke writes over the magic of the
# second, and the older value is what comes back.
run_case "a damaged hive is refused by name and offset" \
    $'sett set \\Registry\\User\\Dam K str first\nsett hive save \\Registry\\User\\Dam hive.hiv\nsett set \\Registry\\User\\Dam K str second\nsett hive save \\Registry\\User\\Dam hive.hiv\nsett delkey \\Registry\\User\\Dam\nhivepoke\nsett hive load hive.hiv' \
    "hive.hiv: not a Sett image (bad magic) at offset 0" "" "CPU EXCEPTION"
run_case "the last known good hive is loaded instead" \
    $'sett set \\Registry\\User\\Dam K str first\nsett hive save \\Registry\\User\\Dam hive.hiv\nsett set \\Registry\\User\\Dam K str second\nsett hive save \\Registry\\User\\Dam hive.hiv\nsett delkey \\Registry\\User\\Dam\nhivepoke\nsett hive load hive.hiv\nsett get \\Registry\\User\\Dam K' \
    "= first" "" "CPU EXCEPTION"
# Section 3: a watcher created after the change still learns the state, and the
# change that follows it is reported in order.
run_case "the Sett notifies a watcher in order" \
    $'sett set \\Registry\\Machine\\Nt V u32 1\nsett watch \\Registry\\Machine\\Nt\nsett set \\Registry\\Machine\\Nt V u32 2\nsett events' \
    "state \\Registry\\Machine\\Nt" "" "CPU EXCEPTION|no events"
# M4, SERVICES.md section 1: a service record is created, started and reported.
run_case "the service manager starts a service" \
    $'sc create t1 /bin/svcrun manual\nsc start t1\nsc query t1' \
    "RUNNING" "" "CPU EXCEPTION|could not start"
# A service is the lowest-priority thing on the machine, and it still runs: a
# sleeping service must cost the console nothing. Every wake-up used to re-enter
# the command-completion path, which printed a prompt, so a service left running
# buried the screen under two prompts a second and pushed the user's own output
# off it. Twelve seconds of a service that sleeps in a loop is about two dozen
# wake-ups; the six prompts this case types are the only ones allowed.
run_max_case "a sleeping service does not flood the console" \
    $'sc delete ptx\nsc create ptx /bin/svcrun manual\nsc start ptx' \
    "Lair:/>:6" 12 "svcrun: running"
# A cycle is refused when the record is written, with the two ends named.
run_case "a dependency cycle is refused" \
    $'sc create c1 /bin/svcrun manual c2\nsc create c2 /bin/svcrun manual c1' \
    "dependency cycle" "" "CPU EXCEPTION|could not write"
# Recovery: a service that exits non-zero restarts after the backoff, and after
# the attempt count is spent it is FAILED with the count. The sleeps give the
# SCM the prompt iterations it needs to run each retry.
run_case "a crash-loop is counted out" \
    $'sc create cf /bin/svcfail manual\nsc start cf\nsleep 12\nsc list\nsleep 12\nsc list\nsleep 12\nsc list' \
    "FAILED after 3" "" "CPU EXCEPTION|could not start" "" "" "" 90
# SERVICES.md section 1.3: the recovery action is stored in the record and shown
# by `query`, and with no action given `sc failure` reports rather than changes.
run_case "the recovery policy is stored and shown" \
    $'sc create rp /bin/svcfail manual\nsc failure rp run:/bin/svcok\nsc query rp\nsc failure rp\nsc delete rp' \
    "onfail=run:/bin/svcok" "" "CPU EXCEPTION|an action is|no such service"
# The action that is not a restart: the named program runs in place of one, and
# because the service is not brought back it is FAILED with the attempt counted.
# This is the half section 1.3 named as missing.
run_case "a failed service runs its recovery program" \
    $'sc create rq /bin/svcfail manual\nsc failure rq run:/bin/svcok\nsc start rq\nsleep 3\nsc query rq\nsc delete rq' \
    "svcok: done" "" "CPU EXCEPTION|PAGE FAULT|an action is" "" "" "" 40
# A start that never appears is that service's failure, not a silent stop: the
# image does not exist, the attempt is counted, and the policy's program runs.
run_case "a start that never appears runs its program" \
    $'sc create rn /bin/nosuchimage manual\nsc failure rn run:/bin/svcok\nsc start rn\nsleep 3\nsc delete rn' \
    "did not appear" "" "CPU EXCEPTION|PAGE FAULT"
# The reset period: two failures then a service that stays up. With the reset
# period still running the streak is kept and `query` shows it; this case is the
# one the next depends on, because a streak that never resets is a crash loop.
run_case "the failure streak is kept before the reset period" \
    $'del flaky.cnt\nsc create rk /bin/svcflaky manual\nsc reset rk 60\nsc start rk\nsleep 20\nsc query rk' \
    "fails=2" "" "CPU EXCEPTION|PAGE FAULT|an action is" "" "" "" 60
# The same service, with the period shortened once it is already up: it has run
# clean that long, so the streak begins again and the failures are forgotten.
# Shortening it after the failures rather than before is deliberate - a failing
# run on this emulated disk can take longer than a short period, and the case
# has to be about the reset and not about how fast the disk is.
run_case "the reset period begins a new streak" \
    $'del flaky.cnt\nsc create rm /bin/svcflaky manual\nsc reset rm 60\nsc start rm\nsleep 25\nsc reset rm 2\nsleep 8\nsc query rm' \
    "fails=0" "" "CPU EXCEPTION|PAGE FAULT|an action is" "" "" "" 80
# A boot service runs before there is a session to log on to: the record is left
# in the image and the next case sees the start in the boot log.
run_case "a boot service is created" \
    $'sc create bsvc /bin/svcok boot\nsc list' \
    "sc: created bsvc|bsvc image=/bin/svcok" "" "CPU EXCEPTION|could not write"
run_case "a service starts before logon" \
    $'sc query bsvc\nsessions\nchronicle -s scm\nsc delete bsvc' \
    "scm: a service started" "" "CPU EXCEPTION|PAGE FAULT"
# The task scheduler: a record with an `every:` trigger runs while the shell
# sleeps, which is where the SCM tick gives it the machine.
run_case "a scheduled task runs on its trigger" \
    $'tasks add tj /bin/svcok every:1\nsleep 4\ntasks list' \
    "tasks: ran tj" "" "CPU EXCEPTION|the table is full|bad trigger"
# SERVICES.md sections 2-4: an account, a logon that makes a session, and the
# identity the console reports afterwards.
run_case "an account logs on to its own session" \
    $'account del m4user\naccount add m4user m4pw\nlogon m4user m4pw\nwhoami\nsessions' \
    "session=1" "" "CPU EXCEPTION|the password" "" "" "" 60
# Two accounts, two sessions: the second logon does not disturb the first.
run_case "two users share the machine" \
    $'account add m4b m4pb\nlogon m4user m4pw\nlogon m4b m4pb\nsessions\nswitch 1\nwhoami' \
    "name=m4b" "" "CPU EXCEPTION|the password" "" "" "" 60
# SERVICES.md section 6 item 6: a locked session runs one command. The refusal
# is what makes the lock a boundary rather than a line of output, and it is in
# the dispatch path, so a command added later cannot forget to ask.
run_case "a locked session runs only unlock" \
    $'account del m4lock\naccount add m4lock m4pw\nlogon m4lock m4pw\nlock\nwhoami\nunlock m4pw' \
    "locked: unlock PASSWORD" "" "CPU EXCEPTION"
# The same lock survives a task that dies: the state is the session's, so a
# faulted logon screen leaves nobody holding a way in. The fault is the point
# here, so this case alone tells the driver to allow it - the rejects below are
# still checked, and every other case keeps its fault scan.
CASE_ARGS=(--allow-fault)
run_case "a task that dies does not unlock the session" \
    $'account del m4lock\naccount add m4lock m4pw\nlogon m4lock m4pw\ncrashdiv &\nsleep 1\nlock\nunlock m4pw\nwhoami' \
    "user=m4lock uid=" "" "KERNEL PANIC|double fault"
# SERVICES.md section 1.2 and section 6 item 3: Stop asks, the service answers
# through the Control value in its own record, and a service that never answers
# is killed when its stop timeout passes - with the kill recorded.
run_case "a service stops when it is asked" \
    $'sc delete svcgood\nsc create svcgood /bin/svcgood\nsc stoptimeout svcgood 5\nsc start svcgood\nsc stop svcgood\nsleep 3\nsc query svcgood' \
    "svcgood: stopped on request" "" "CPU EXCEPTION"
run_case "a service that ignores STOP is killed and the kill audited" \
    $'sc delete svcstub\nsc create svcstub /bin/svcstub\nsc stoptimeout svcstub 1\nsc start svcstub\nsc stop svcstub\nsleep 3\nchronicle -s scm' \
    "ignored STOP and was killed" "" "CPU EXCEPTION"
# SERVICES.md section 3: a profile is not just a name on disk. The first logon
# makes /Users/<name> with the directories the section lists, so a program has
# somewhere to write before the user has run one.
run_case "a profile is created with its directories" \
    $'account del m4prof\naccount add m4prof m4pw\nlogon m4prof m4pw\ndir /Users/m4prof\ndir /Users/m4prof/AppData' \
    "Documents|Roaming" "" "CPU EXCEPTION|no-profile" "" "" "" 60
# Section 3: deleting a profile is a transaction. A live session holds it, and
# the refusal leaves it whole - the profile is still there afterwards.
run_case "a profile is not deleted while it is in use" \
    $'account del m4b2\naccount add m4b2 m4pw\nlogon m4b2 m4pw\nprofile delete m4b2\ndir /Users/m4b2' \
    "is in use; log that session off first|Documents" "" "CPU EXCEPTION|was not deleted" "" "" "" 60
# The shell's own directory is not deletable either: log off, `cd` there, ask,
# and the profile is still there afterwards.
run_case "a profile holding the shell's directory is not deleted" \
    $'account del m4b5\naccount add m4b5 m4pw\nlogon m4b5 m4pw\nlogoff\ncd /Users/m4b5\nprofile delete m4b5\ncd /\ndir /Users/m4b5' \
    "holds the directory you are in|Documents" "" "CPU EXCEPTION|was not deleted" "" "" "" 60
# Section 6 item 7: created, used, logged off and deleted with no leaked handle
# and no leaked file. The volume has to be clean before the gate means anything,
# so `repair` runs twice without `fix`: two reports of the same volume are only
# both clean if the earlier cases left nothing behind, which is the claim. (An
# earlier version of this comment said the first pass fixed the drift; `repair`
# only reports, and a gate that repairs before asserting cannot see the leak it
# exists to catch.) The delete then says what went; the `dir` proves the
# directory is gone, and the closing `repair` proves the delete left neither an
# orphan block nor a lost one.
run_case "the volume is clean before the profile gate" \
    $'repair\nrepair' \
    "REPAIR_CLEAN" "" "CPU EXCEPTION|REPAIR_ISSUES|REPAIR_TROUBLE" "" "" "" 60
run_case "a profile is used, logged off and deleted" \
    $'account del m4b3\naccount add m4b3 m4pw\nlogon m4b3 m4pw\ntouch /Users/m4b3/Documents/note.txt\nlogoff\nprofile delete m4b3\ndir /Users/m4b3\nrepair' \
    "profile: deleted m4b3|No such dir|REPAIR_CLEAN" "" "CPU EXCEPTION|was not deleted|was not removed|is in use" "" "" "" 90
# Deleting a profile that is not there is reported, not invented.
run_case "deleting a profile that is not there is refused" \
    $'account del m4b4\naccount add m4b4 m4pw\nprofile delete m4b4' \
    "has no profile on disk" "" "CPU EXCEPTION|profile: deleted"
# M6: a per-user file association is registered through the Sett and `open`
# runs the handler with the file path - the desktop workflow the scorecard's
# "Use the desktop" row is blocked on. `head` is a real /bin program, so its
# first line proves the handler was launched with the document it was given.
run_case "shell file operations and associations work end to end" \
    $'account del m6assoc\naccount add m6assoc m6pw\nlogon m6assoc m6pw\nassoc .txt head\nassoc .txt\nopen /docs/notes.txt' \
    "opens with head|Mellivora OS Developer Notes" \
    "" "CPU EXCEPTION|sign in before|could not be started|File not found|no handler" "" "" "" 90
# M6 row 5: `pkg install` accepts a local path and keeps the source file's
# type, so a program installed into a PATH directory runs by name. A per-user
# association is then registered, queried, opened and deleted, the package is
# removed, and the profile is cleaned up so `repair` proves a clean volume.
# The handler's own output is not asserted here: head prints with SYS_PUTCHAR,
# which draws on the console and does not mirror to COM1, and by the time this
# case ends the console has scrolled past the document's first line anyway. What
# the transcript can carry is the association's verdict and head's only failure
# path, which SYS_PRINT does print - so "opened handler" plus the absence of
# "head: cannot open file" is the claim that the association opened the
# document with the handler that read it.
run_case "a package installs registers opens and uninstalls cleanly" \
    $'account del m6pkg\naccount add m6pkg m6pw\nlogon m6pkg m6pw\ncd /games\npkg remove hello\npkg install /bin/hello\nhello\nassoc .txt head\nassoc .txt\nopen /docs/notes.txt\nassoc .txt delete\npkg remove hello\ncd /\nlogoff\nprofile delete m6pkg\nrepair' \
    "Installed: hello|Hello, World! Welcome to Mellivora OS!|[assoc] per-user association saved|[assoc] association queried|[assoc] opened handler|[assoc] per-user association removed|Removed: hello|profile: deleted m6pkg|REPAIR_CLEAN" \
    "" "CPU EXCEPTION|PAGE FAULT|sign in before|could not be started|no handler|head: cannot open file|REPAIR_ISSUES" "" "" "" 90
# M6 exit criterion, part 2: that package is associated with a file type,
# opened through the association, sent to a cancellable print queue, and
# uninstalled - with the profile removed and repair proving nothing was left
# behind, which is the command-line lifecycle.
run_case "installed software is associated printed and uninstalled" \
    $'account del m6exit\naccount add m6exit m6pw\nlogon m6exit m6pw\ncd /games\npkg remove hello\npkg install /bin/hello\nassoc .txt hello\nopen /docs/notes.txt\nprint /docs/notes.txt\nprint /docs/poem.txt\nprintcancel 1\nprintflush\nassoc .txt delete\npkg remove hello\ncd /\nlogoff\nprofile delete m6exit\nrepair' \
    "Hello, World! Welcome to Mellivora OS!|print: job 1 cancelled|print: job 2 done|Unregistered: hello|profile: deleted m6exit|REPAIR_CLEAN" \
    "" "CPU EXCEPTION|PAGE FAULT|no handler|could not be started|REPAIR_ISSUES" "" "" "" 90
# M6: the print spooler queues three jobs, cancels the middle one, and flushes
# the other two - the queue semantics the scorecard's Print row is blocked on.
run_case "print queue cancels one job and completes the others" \
    $'print /docs/notes.txt\nprint /docs/poem.txt\nprint /docs/todo.txt\nprintcancel 2\nprintflush\nprintq' \
    "print: job 1 done|print: job 3 done|2  cancelled /docs/poem.txt" \
    "" "CPU EXCEPTION|queue full|no such" "" "" "" 20
run_case "background job reaped"     "hello &"               "No background jobs" "ps"
run_case "DHCP + DNS"                "dhcp"                  "ANSWER SECTION"     "dig example.com"
# NETWORK.md section 3: loopback is a real interface, so the stack answers its
# own echo requests without a NIC or a second machine in the way.
run_case "loopback answers its own echo"  "ping 127.0.0.1"        "4/4 packets received" "" "CPU EXCEPTION|PAGE FAULT|timed out"
# A literal address is its own answer: no DNS server knows "127.0.0.1", and
# before the resolver learned to read one, curl could not reach a loopback
# server at all.
run_case "a literal address resolves"     "dig 127.0.0.1"         "A       127.0.0.1"     "" "CPU EXCEPTION|PAGE FAULT|no such host"
# NETWORK.md section 10: two programs talk over the loopback interface. The
# server parks in accept and the client in connect, so the shell has to stay
# usable while both wait - and the request has to come back with a status line.
# NETWORK.md section 4: a folder is exported, browsed and opened as a session.
# Three cases, because each one proves a different half of the protocol: the
# browse needs no key, the session needs the right one, and a wrong key is
# refused rather than served.
run_case "a share is exported and browsed" \
    $'net share docs /docs s3cret\nnet view 127.0.0.1' \
    "Shared: docs = /docs|docs" "" \
    "CPU EXCEPTION|PAGE FAULT|cannot reach|drop" "" "" "" 30
run_case "a share session lists the exported folder" \
    $'net share docs /docs s3cret\nnet use 127.0.0.1 docs s3cret' \
    "Session on docs|readme.txt|notes.txt" "" \
    "CPU EXCEPTION|PAGE FAULT|refused|dropped" "" "" "" 30
run_case "a share file is read over the session" \
    $'net share docs /docs s3cret\nnet get 127.0.0.1 docs todo.txt s3cret' \
    "[x] Shell tab completion|Ctrl+C program abort" "" \
    "CPU EXCEPTION|PAGE FAULT|refused|dropped" "" "" "" 30
run_case "a wrong share secret is refused" \
    $'net share docs /docs s3cret\nnet use 127.0.0.1 docs wrongm' \
    "dropped the session" "" \
    "CPU EXCEPTION|PAGE FAULT|Session on" "" "" "" 30
run_case "a writable share takes a file over the wire" \
    $'net share /rw docs /docs s3cret\nnet put 127.0.0.1 docs /docs/todo.txt s3cret' \
    "bytes to the share" "" \
    "CPU EXCEPTION|PAGE FAULT|refused|no such local file" "" "" "" 30
run_case "a read-only share refuses a write" \
    $'net share docs /docs s3cret\nnet put 127.0.0.1 docs /docs/todo.txt s3cret' \
    "refused the write" "" \
    "CPU EXCEPTION|PAGE FAULT|Wrote " "" "" "" 30
run_case "a share mounts as a volume" \
    $'net share docs /docs s3cret\nnet use 127.0.0.1 docs /mnt s3cret\ndir /mnt' \
    "Mounted /mnt from docs|readme.txt" "" \
    "CPU EXCEPTION|PAGE FAULT|could not open a session" "" "" "" 40
# The shell's redirect is a file operation and must behave like one. Three
# things were wrong and all three failed silently: the name was taken whole, so
# `> /dir/name` stored an entry nothing could look up; `>` appended instead of
# replacing, because the append flag was recorded and never read; and a mount
# was unreachable, so the write landed on the volume under the mount's name.
# One line, so the driver's --expect reads the command's output and not the
# echoed text: "AAABBB" cannot appear in the command itself, only in a file
# that `>` failed to truncate.
run_case "the redirect takes a path and replaces" \
    'mkdir /rdir; echo AAA > /rdir/f.txt; echo BBB >> /rdir/f.txt; echo CCC > /rdir/f.txt; cat /rdir/f.txt' \
    "CCC" "" "CPU EXCEPTION|AAABBB|File not found"
# The redirector is a file system, so `>` reaches a share like any other mount.
# The file is removed from the export again: the suite shares one image.
run_case "the redirect writes through a mounted share" \
    $'net share /rw docs /docs s3cret\nnet use 127.0.0.1 docs /mnt s3cret\necho WIRE > /mnt/rtest.txt\ncat /mnt/rtest.txt\ndel /docs/rtest.txt' \
    "WIRE" "" "CPU EXCEPTION|PAGE FAULT|File not found|no such" "" "" "" 40
# The account is deleted again at the end: the suite shares one image, and a
# stray account changes the user count the quota and profile cases assert on.
run_case "a password is proved to the other machine" \
    $'account del alice\naccount add alice secret1\nnet share docs /docs s3cret\nnet logon 127.0.0.1 alice secret1\naccount del alice' \
    "Logged on as alice on 127.0.0.1" "" \
    "CPU EXCEPTION|PAGE FAULT|refused the logon" "" "" "" 40
run_case "a wrong password is refused across the network" \
    $'account del alice\naccount add alice secret1\nnet share docs /docs s3cret\nnet logon 127.0.0.1 alice wrongpw\naccount del alice' \
    "refused the logon" "" \
    "CPU EXCEPTION|PAGE FAULT|Logged on as" "" "" "" 40
# The service writes to the console while it runs, which scrolls the verdict
# off the screen, so the assertion is on the boot log lines the SCM emits.
# `svcrun` is the fixture that ignores STOP, so the honest end state is the
# SCM's own kill rather than a "stopped" line the kernel never writes; the
# stop timeout is shortened so the case does not sit through the 30 s default.
run_case "a remote service is started and stopped over the share" \
    $'sc create pt /bin/svcrun manual\nsc stoptimeout pt 5\nnet share /admin docs /docs s3cret\nnet svc 127.0.0.1 docs pt start s3cret\nsc stop pt\nsleep 6\nsc delete pt' \
    "scm: a service started|scm: stop requested|ignored STOP and was killed" "" \
    "CPU EXCEPTION|PAGE FAULT|refused the session" "" "" "" 40
# The stored job is deleted again: the printer gate further down asserts the
# volume is clean, and a spool file left behind fails it.
run_case "a document is printed on the other machine" \
    $'net share docs /docs s3cret\nnet print 127.0.0.1 docs /docs/todo.txt s3cret\nprintq\nprintflush\ndel /Spool-todo.txt' \
    "Queued job |Spool-todo.txt|Deleted" "" \
    "CPU EXCEPTION|PAGE FAULT|could not store the job" "" "" "" 40
# RPC (NETWORK.md section 5): a call carries an interface id, a version and an
# operation, and the far machine's answer comes back inside the reply frame.
# The value is asserted through `sett get`, not through the GET's own echo: the
# key is set and read in one boot, because a Sett write only reaches the volume
# when the machine shuts down cleanly, and a case boots, runs and is killed.
run_case "configuration is set and read on the other machine" \
    $'net share /admin /rw docs /docs s3cret\nnet cfg 127.0.0.1 docs set \\Registry\\Machine\\RpcDemo\\Host far-side s3cret\nnet cfg 127.0.0.1 docs get \\Registry\\Machine\\RpcDemo\\Host s3cret\nsett get \\Registry\\Machine\\RpcDemo Host' \
    "net: set \\Registry\\Machine\\RpcDemo\\Host|= far-side" "" \
    "CPU EXCEPTION|PAGE FAULT|refused|dropped|status 8" "" "" "" 60
# A value the case never writes: the binding the far machine published for
# itself at boot. Seeing it come back is a GET that read the far registry
# rather than an echo of an argument.
run_case "a published binding is read over the wire" \
    $'net share /admin docs /docs s3cret\nnet cfg 127.0.0.1 docs get \\RpcControl\\mv.rpc/config s3cret' \
    "= 1.0" "" \
    "CPU EXCEPTION|PAGE FAULT|could not open a session|the server refused" "" "" "" 40
# A value that is not there is a status, not a silent empty string: the
# difference between "the setting is blank" and "there is no such setting" is
# the whole reason the reply has a status field.
run_case "a missing configuration value is a status" \
    $'net share /admin docs /docs s3cret\nnet cfg 127.0.0.1 docs get \\Registry\\Machine\\RpcDemo\\Absent s3cret' \
    "status 8" "" \
    "CPU EXCEPTION|PAGE FAULT|could not open a session" "" "" "" 40
# The management interface is not public: the call needs a session, and a
# session needs the secret. The server drops the connection instead of
# answering, which is how a bad key looks from the client side.
run_case "an rpc call needs the share secret" \
    $'net share /admin docs /docs s3cret\nnet cfg 127.0.0.1 docs get \\Registry\\Machine\\RpcDemo\\Host wrongms' \
    "(wrong secret?)" "" \
    "CPU EXCEPTION|PAGE FAULT|net: set " "" "" "" 40
run_case "the other machine's event log is read" \
    $'net share /admin docs /docs s3cret\nnet log 127.0.0.1 docs s3cret' \
    "Event log: the last |records" "" \
    "CPU EXCEPTION|PAGE FAULT|nothing recorded|could not be read" "" "" "" 40
# The binding table, which is what a client reads out of \RpcControl before it
# has an id to call: the machine serves these two and says so.
run_case "the rpc binding table is served" \
    "net iface" \
    "Interfaces served:|mv.rpc/config|mv.rpc/eventlog" "" \
    "CPU EXCEPTION|PAGE FAULT|serves no interfaces"
# NETWORK.md section 7. Loopback is exempt from the firewall by contract, so
# these cases cover the rule store and the one thing loopback cannot show - the
# block itself is proved on the wire in tests/test_two_vms.sh, where two
# machines have addresses that are not each other's.
run_case "a firewall rule is stored where the next boot reads it" \
    $'net fw add tcp 4450\nnet fw list\nsett get \\Registry\\Machine\\System\\Firewall Rule0' \
    "0  tcp 4450 any|= tcp 4450 any" "" \
    "CPU EXCEPTION|PAGE FAULT|not added"
# Deleting one rule shifts the ones after it down, in memory and in the store:
# the rule that was second is now first, under the name the next boot reads.
run_case "a deleted firewall rule leaves the store compact" \
    $'net fw add udp 53 any\nnet fw add tcp 8000 10.0.0.0/24\nnet fw del 0\nnet fw list' \
    "fw: rule 0 removed|0  tcp 8000 10.0.0.0/24" "" \
    "CPU EXCEPTION|PAGE FAULT|no such rule"
# The store is the source of truth: a rule written with `sett set` is picked up
# by `reload`, and a line that does not parse is refused (and counted) rather
# than silently ignored - the difference between a typo and a policy.
run_case "the firewall reloads its rules from the store" \
    $'sett set \\Registry\\Machine\\System\\Firewall Rule0 str nonsense\nsett set \\Registry\\Machine\\System\\Firewall Rule1 str tcp 4450 any\nnet fw reload\nnet fw list' \
    "reloaded 1 rule(s), and refused 1|0  tcp 4450 any" "" \
    "CPU EXCEPTION|PAGE FAULT|reloaded 0"
run_case "the firewall is on until it is told otherwise" \
    $'net fw\nnet fw off\nnet fw\nnet fw on\nnet fw' \
    "Firewall: on|Firewall: off|fw: on" "" \
    "CPU EXCEPTION|PAGE FAULT"
# The other half of the contract: an address on this machine is not an inbound
# connection, so a loopback server is reachable with no rule at all and the
# counters stay at zero - not "one connection, admitted by an exemption".
run_case "loopback is not counted as an inbound connection" \
    $'httpd 8000 &\ncurl http://127.0.0.1:8000/script.bat\nnet fw' \
    "HTTP/1.0 200 OK|Blocked: 0" "" \
    "CPU EXCEPTION|PAGE FAULT|connection failed" "" "" "" 40
# NETWORK.md section 6: a remote console is a command line for the other
# machine's console. On one machine it is refused by name rather than left to
# time out: the console is what would execute the command, and it is the thing
# waiting for the answer.
run_case "a console refuses this machine's own address" \
    $'net share /admin docs /docs s3cret\nnet console 127.0.0.1 docs s3cret dir /docs' \
    "that address is this machine" "" \
    "CPU EXCEPTION|PAGE FAULT|readme.txt" "" "" "" 40
# The secret is not optional here: a console reachable without one is the thing
# section 6 says must not exist.
run_case "a console will not start without a secret" \
    "net console 127.0.0.1 docs" \
    "net console HOST SHARE SECRET" "" \
    "CPU EXCEPTION|PAGE FAULT|remote: " "" "" "" 40
# NETWORK.md section 6: administration is a privilege, not a consequence of
# holding a secret. A share exported for reading is a share; it is not a way to
# run commands as SYSTEM, so the management requests are refused by name.
run_case "a file share refuses administration" \
    $'net share docs /docs s3cret\nnet cfg 127.0.0.1 docs get \\RpcControl\\mv.rpc/config s3cret\nnet svc 127.0.0.1 docs nosuch start s3cret' \
    "status 5 (the share is not /admin)|that share is not an administration share" "" \
    "CPU EXCEPTION|PAGE FAULT|= 1.0" "" "" "" 40
run_case "an administration share allows it" \
    $'net share /admin /rw adm /docs admsecret\nnet cfg 127.0.0.1 adm get \\RpcControl\\mv.rpc/config admsecret\nnet cfg 127.0.0.1 adm set \\Registry\\Machine\\Demo\\K far admsecret' \
    "= 1.0|net: set \\Registry\\Machine\\Demo\\K" "" \
    "CPU EXCEPTION|PAGE FAULT|not an administration share" "" "" "" 40
run_case "a loopback server answers a request" \
    $'httpd 8000 &\ncurl http://127.0.0.1:8000/script.bat' \
    "HTTP/1.0 200 OK|Hello from batch file" "" \
    "CPU EXCEPTION|PAGE FAULT|connection failed" "" "" "" 40
run_case "VBE framebuffer + font"    "fonttest"              ""                   "" "CPU EXCEPTION|PAGE FAULT"
run_case "sbrk heap growth"           "sbrk_test"             "SBRK_BIG_OK"        "" "CPU EXCEPTION|PAGE FAULT|Test FAILED"
CASE_ARGS=(--expect-task-faults 1)
run_case "user/kernel memory isolation" "memprot_test"        "MEMPROT_OK"         "" "CPU EXCEPTION|MEMPROT_FAIL"
CASE_ARGS=(--expect-task-faults 2)
run_case "mmap/mprotect/munmap"         "vmtest"                "VM_OK"              "" "CPU EXCEPTION|VMTEST_FAIL"
CASE_ARGS=(--expect-task-faults 4)
run_case "demand-zero + partial munmap"  "vmtest2"               "VM2_OK"             "" "CPU EXCEPTION|VMTEST2_FAIL"
CASE_ARGS=(--expect-task-faults 3)
run_case "file-backed mmap"              "vmtest3"               "VM3_OK"             "" "CPU EXCEPTION|VMTEST3_FAIL"
CASE_ARGS=(--expect-task-faults 1)
run_case "heap on the VMM"               "heaptest"              "HEAP_OK"            "" "CPU EXCEPTION|HEAPTEST_FAIL|PAGE FAULT"
run_case "shared file mapping writes back" "vmtest4"             "VM4_OK"             "" "CPU EXCEPTION|VMTEST4_FAIL"
run_case "shared mappings are coherent"   "vmtest5"               "VM5_OK"             "" "CPU EXCEPTION|VMTEST5_FAIL"
run_case "stack guard + growth"          "stack_test"            "STACK_GROW_OK"      "" "CPU EXCEPTION|PAGE FAULT|STACK_FAIL"
# The guard page must kill the offending task and nothing else: the shell has to
# survive and run the next command.
CASE_ARGS=(--allow-fault)
run_case "stack overflow contained"      "stack_overflow"        "task killed|Hello, World!"        "hello" "CPU EXCEPTION|STACK_FAIL|*** PAGE FAULT ***|KERNEL PANIC|double fault|triple fault"
CASE_ARGS=()
# Every launch unmaps the lower 48 stack pages of the image it replaces. Their
# frames are private to that task, so dropping the mapping has to return them:
# a fork+exec loop must not walk the free-page count down.
run_case "launch does not leak frames"   "stack_leak_test"       "STACKLEAK_OK"       "" "CPU EXCEPTION|STACKLEAK_FAIL" "" "" "" 40
# A task torn down by a signal never runs its own exit path, so the kill has to
# release what it mapped - frames, page-cache references and page tables.
run_case "signal kill releases memory"   "kill_leak_test"        "KILLLEAK_OK"        "" "CPU EXCEPTION|KILLLEAK_FAIL"
# The stack top is chosen per launch, so the same command has to land in a
# different place each time it runs. exec keeps its top on purpose (it reuses
# the task's existing mapping window), so this uses real launches.
run_varying_case "stack top is randomised"  "stack_aslr_test"     "ASLR_TOP [0-9a-f]\{8\}"
# A new task's window is a copy of the shell's, so the launcher has to clear
# what the previous program left above its own image: its heap, its mmap scratch
# and its whole user stack. stale_write fills all of that with a marker and
# stale_probe looks for it at a fixed address and across the stack window.
run_case "no stale bytes from the last program" "stale_write" "STALE_WROTE_OK" "stale_probe" "CPU EXCEPTION|STALE_LEAK|fault"
# Reliability: arm a fault, do the operation, require the error path to work.
# OOM at every depth of the fork path (with the free-page count checked after
# each), a disk whose writes all fail, and a dropped network frame that the
# resolver retries past. `dhcp` first, because the network section needs the NIC.
run_case "fault injection: OOM, disk, net" "dhcp" "FAULT_OK" "fault_inject_test" "CPU EXCEPTION|FAULT_FAIL"

# Above 128 MB, physical frames live beyond the boot identity map: the allocator
# walks free-list nodes that are not mapped yet, the fault handler faults on its
# own frame zeroing, and a forked share is tracked in cow_ref only if the table
# covers every frame the allocator can hand out. These cases boot a guest whose
# RAM is well past that boundary; the same programs also run on the 128 MB
# default above, so a failure here is specific to the high-memory paths.
#
# vmtest2 asks for specific hints (256 MB and 320 MB), so it needs a guest whose
# demand-zone base is below them: 192 MB is the smallest RAM above the identity
# map and still leaves the historical hints valid.
CASE_ARGS=(--expect-task-faults 2)
run_case "high memory: fork + COW + munmap" "vmtest"            "VM_OK"              "" "CPU EXCEPTION|VMTEST_FAIL" 384
CASE_ARGS=(--expect-task-faults 4)
run_case "high memory: demand-zero pages"   "vmtest2"           "VM2_OK"             "" "CPU EXCEPTION|VMTEST2_FAIL" 192
run_case "high memory: copy-on-write fork"  "cow_test"          "COW_OK"             "" "CPU EXCEPTION|COW_FAIL|PAGE FAULT" 384
CASE_ARGS=(--expect-task-faults 1)
run_case "high memory: heap workload"       "heaptest"          "HEAP_OK"            "" "CPU EXCEPTION|HEAPTEST_FAIL|PAGE FAULT" 384
# The file paths read a block straight into a frame that may sit above the
# identity map, so they exercise the handler's nested-fault path too.
CASE_ARGS=(--expect-task-faults 3)
run_case "high memory: file-backed mapping" "vmtest3"           "VM3_OK"             "" "CPU EXCEPTION|VMTEST3_FAIL" 384
run_case "high memory: shared coherence"    "vmtest5"           "VM5_OK"             "" "CPU EXCEPTION|VMTEST5_FAIL" 384

if [ "$failures" -ne 0 ]; then
    fail "$failures runtime case(s) failed"
fi

echo "  PASS  all runtime cases"
exit 0

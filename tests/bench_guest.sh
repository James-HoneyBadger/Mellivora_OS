#!/usr/bin/env bash
#
# bench_guest.sh - the guest side of the Latency and Footprint gates.
#
# docs/ROADMAP.md's gate table names numbers and says `make check` must measure
# and report them. `make bench` times host make targets, so until this script
# existed nothing measured the machine under test. programs/perf_test.asm runs
# inside the guest and prints the raw counts.
#
# The counts are TSC cycles, not microseconds. The TSC rate is not
# architectural and varies with the emulator and host (the same syscall has
# measured 239 to 1040 cycles on four different machines), so absolute cycle
# counts are not portable from one machine to another. They are still what a
# regression gate can stand on when both sides were measured by the same QEMU
# on the same host, which is why there are two modes:
#
#   baseline mode (default): compare against benchmark/guest-<profile>.txt,
#       the numbers recorded on the profile machine. `make check` uses this.
#   control mode (--control IMG): boot the candidate and IMG alternately and
#       gate the candidate against IMG with the same tolerances. This is the
#       portable form: host speed and TSC rate cancel out, leaving only the
#       difference between the two kernels. CI uses this against the previous
#       release, so a shared runner's slower emulation cannot masquerade as a
#       kernel regression.
#
# Both modes always enforce the portable gates: the idle footprint must stay
# below the roadmap's 16 MB, the calibration sleep must consume about 50 ticks,
# and the cycle counts must be physically plausible.
#
# Usage:
#   tests/bench_guest.sh                  check against the recorded baseline
#   tests/bench_guest.sh --control IMG    A/B gate against a control image
#   tests/bench_guest.sh --update         record the current numbers as baseline
#
# Env:
#   MV_PROFILE     machine profile (default: tests/machine_profile.sh's default)
#   GUEST_ALLOW_SKIP=1  exit 0 when QEMU is missing (make check sets this)
#
# Exits 0 when every metric is within tolerance, 1 otherwise.

set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
UPDATE=0
CONTROL=""
image_arg=""
while [ $# -gt 0 ]; do
    case "$1" in
        --update) UPDATE=1 ;;
        --control)
            [ $# -ge 2 ] || { echo "usage: tests/bench_guest.sh --control IMG" >&2; exit 1; }
            CONTROL="$2"
            shift
            ;;
        -*) ;;
        *) [ -z "$image_arg" ] && image_arg="$1" ;;
    esac
    shift
done
IMAGE="${image_arg:-${GUEST_IMAGE:-$ROOT/mellivora.img}}"
DRIVE="$ROOT/tools/qemu_drive.py"
BASELINE_DIR="$ROOT/benchmark"

. "$ROOT/tools/machine_profile.sh"

# Tolerances. A syscall and a yield are pure CPU work; a spawn reads the disk, so
# it is allowed more room. These are regression bounds, not targets: a number
# that improves is always accepted.
TOL_SYSCALL=${TOL_SYSCALL:-1.5}
TOL_YIELD=${TOL_YIELD:-1.5}
TOL_SPAWN=${TOL_SPAWN:-2.0}

# How many times the harness boots each image. The guest shares the host with
# whatever else is running, and a single sample can be two to three times
# slower through no fault of the code under test. Taking the best of several
# measures what the machine can do rather than who else was awake, which is
# what a regression gate should compare. A real regression lifts every run,
# so the minimum still moves.
GUEST_RUNS=${GUEST_RUNS:-3}
# The A/B control mode compares two noisy distributions rather than one noisy
# distribution against a fixed number, so it boots each image more times and
# compares medians, which are robust to the one-in-five runs the host steals.
GUEST_RUNS_AB=${GUEST_RUNS_AB:-5}

# The gate, from the roadmap: < 16 MB of RAM in use when the machine is idle.
FOOTPRINT_LIMIT_KB=16384

fail() {
    printf '  FAIL  %s\n' "$*" >&2
    exit 1
}

# SHA-256 of a file, using whichever tool the host ships. Both Linux CI and a
# developer Mac have one of these.
hash_file() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | awk '{print $1}'
    elif command -v shasum >/dev/null 2>&1; then
        shasum -a 256 "$1" | awk '{print $1}'
    else
        fail "guest benchmark: neither sha256sum nor shasum is available"
    fi
}

if [ ! -f "$IMAGE" ]; then
    fail "guest benchmark: disk image not found: $IMAGE (run 'make full' first)"
fi
if ! command -v python3 >/dev/null 2>&1; then
    fail "guest benchmark: python3 is required"
fi
if ! python3 -c 'import sys; sys.exit(0)' 2>/dev/null; then
    fail "guest benchmark: python3 does not run"
fi
if [ ! -f "$DRIVE" ]; then
    fail "guest benchmark: missing $DRIVE"
fi

# Boot a private copy, never the supplied image: the harness itself writes
# nothing, but a disposable copy proves by construction that the source
# cannot be touched by a guest that misbehaves. The source hash is recorded
# before the run and checked again afterwards as evidence.
SOURCE_IMAGE="$IMAGE"
src_hash_before="$(hash_file "$SOURCE_IMAGE")"
workdir="$(mktemp -d)" || fail "guest benchmark: cannot create a private work directory"
work_image="$workdir/guest.img"
if [ "$(uname -s)" = Darwin ]; then
    cp -c "$SOURCE_IMAGE" "$work_image" || cp "$SOURCE_IMAGE" "$work_image" ||
        fail "guest benchmark: cannot copy the disk image"
else
    cp --reflink=auto --sparse=always "$SOURCE_IMAGE" "$work_image" ||
        fail "guest benchmark: cannot copy the disk image"
fi
IMAGE="$work_image"

src_dirty=0
verify_source_unchanged() {
    local after
    after="$(hash_file "$SOURCE_IMAGE" 2>/dev/null || true)"
    if [ "$after" != "$src_hash_before" ]; then
        src_dirty=1
        echo "  FAIL  guest benchmark: the source image changed during the run" >&2
    fi
}
trap 'verify_source_unchanged; rm -rf "$workdir"; [ "$src_dirty" = 0 ] || exit 1' EXIT

BASELINE="$BASELINE_DIR/guest-$MV_PROFILE.txt"
MEM_MB="$(mv_machine_mem)"

if ! mv_machine_supported; then
    # The kernel refuses this profile at boot, so there is nothing to time.
    echo "  SKIP  guest benchmark: profile '$MV_PROFILE' is below the CPU floor"
    exit 0
fi

OUT="$BASELINE_DIR/latest-guest-$MV_PROFILE.txt"
mkdir -p "$BASELINE_DIR"

# The harness prints one KEY=VALUE per line and PERF_OK last. --wait covers the
# spawn loop: eight fork+exec+wait cycles plus the calibration sleep of 500 ms
# is a couple of seconds, but a cold page cache is slower.
value_in() {
    sed -n "s/.*$2=\([0-9][0-9]*\).*/\1/p" "$1" | head -1
}

# Boot one image and print one "ticks=.. syscall=.. .." line on stdout.
measure_one() {
    local img="$1" label="$2"
    local r_ticks r_syscall r_yield r_spawn r_free_boot r_free_now r_per_tick
    local pair varname key v

    if ! timeout 180 python3 "$DRIVE" "$img" "perf_test" --wait 60 \
            --out "$OUT" >/dev/null 2>"$OUT.err"; then
        if [ "${GUEST_ALLOW_SKIP:-0}" = "1" ] && ! command -v qemu-system-x86_64 >/dev/null 2>&1 \
                && ! command -v qemu-system-i386 >/dev/null 2>&1; then
            echo "  SKIP  guest benchmark: no QEMU found on this host"
            exit 0
        fi
        cat "$OUT.err" >&2 2>/dev/null || true
        fail "guest benchmark ($label): perf_test did not run cleanly (see $OUT.err)"
    fi

    if grep -q 'PERF_FAIL' "$OUT" 2>/dev/null; then
        fail "guest benchmark ($label): perf_test reported $(grep -o 'PERF_FAIL[A-Z_]*' "$OUT" | head -1)"
    fi
    if ! grep -q 'PERF_OK' "$OUT" 2>/dev/null; then
        fail "guest benchmark ($label): no PERF_OK in the guest output (see $OUT)"
    fi

    r_ticks="$(value_in "$OUT" PERF_TICKS_SLEPT)"
    r_syscall="$(value_in "$OUT" PERF_SYSCALL_CYC)"
    r_yield="$(value_in "$OUT" PERF_YIELD_CYC)"
    r_spawn="$(value_in "$OUT" PERF_SPAWN_CYC)"
    r_free_boot="$(value_in "$OUT" PERF_FREE_PAGES_BOOT)"
    r_free_now="$(value_in "$OUT" PERF_FREE_PAGES_NOW)"
    r_per_tick="$(value_in "$OUT" PERF_CYCLES_PER_TICK)"

    for pair in r_ticks:PERF_TICKS_SLEPT r_syscall:PERF_SYSCALL_CYC \
                r_yield:PERF_YIELD_CYC r_spawn:PERF_SPAWN_CYC \
                r_free_boot:PERF_FREE_PAGES_BOOT r_free_now:PERF_FREE_PAGES_NOW \
                r_per_tick:PERF_CYCLES_PER_TICK; do
        varname="${pair%%:*}"; key="${pair##*:}"
        eval "v=\$$varname"
        [ -n "$v" ] || fail "guest benchmark ($label): PERF output is missing $key (see $OUT)"
    done

    echo "ticks=$r_ticks syscall=$r_syscall yield=$r_yield spawn=$r_spawn free_boot=$r_free_boot free_now=$r_free_now cpt=$r_per_tick"
}

# Fold several measure_one lines into best-of-each-metric. The first boot's
# footprint figures are kept: nothing allocates after boot, so they are the
# idle figures. Prints one line on stdout.
best_of() {
    local line kv key val n=0
    local ticks="" cpt="" free_boot="" free_now="" sys="" yld="" spn=""
    while IFS= read -r line; do
        [ -n "$line" ] || continue
        n=$((n + 1))
        for kv in $line; do
            key="${kv%%=*}"; val="${kv#*=}"
            case "$key" in
                ticks) ticks="$val" ;;
                cpt) cpt="$val" ;;
                free_boot) [ -z "$free_boot" ] && free_boot="$val" ;;
                free_now) free_now="$val" ;;
                syscall) [ -z "$sys" ] || [ "$val" -lt "$sys" ] && sys="$val" ;;
                yield) [ -z "$yld" ] || [ "$val" -lt "$yld" ] && yld="$val" ;;
                spawn) [ -z "$spn" ] || [ "$val" -lt "$spn" ] && spn="$val" ;;
            esac
        done
    done
    echo "ticks=$ticks syscall=$sys yield=$yld spawn=$spn free_boot=$free_boot free_now=$free_now cpt=$cpt runs=$n"
}

# Print the five fields the caller folds, from one "ticks=.." line.
pick() {
    local line="$1" name="$2"
    for kv in $line; do
        [ "${kv%%=*}" = "$name" ] && { printf '%s' "${kv#*=}"; return 0; }
    done
}

# Median of its arguments. Numeric sort handles the ordering; awk picks the
# middle value (or the mean of the two middle values for an even count).
median() {
    printf '%s\n' "$@" | sort -n | awk '
        { a[NR] = $1 }
        END {
            if (NR % 2) print a[(NR + 1) / 2]
            else printf "%d\n", int((a[NR / 2] + a[NR / 2 + 1]) / 2)
        }'
}

if [ -n "$CONTROL" ]; then
    # ---- A/B control mode ------------------------------------------------
    if [ "$UPDATE" = "1" ]; then
        fail "guest benchmark: --update cannot be combined with --control"
    fi
    if [ ! -f "$CONTROL" ]; then
        fail "guest benchmark: control image not found: $CONTROL"
    fi
    echo "  guest benchmark: profile $MV_PROFILE, ${MEM_MB} MB (A/B control)"
    echo "  candidate image: $IMAGE"
    echo "  control image:   $CONTROL"

    sys_ratios=() yld_ratios=() spn_ratios=()
    cand_sys=() cand_yld=() cand_spn=()
    ctrl_sys=() ctrl_yld=() ctrl_spn=()
    free_boot="" free_now="" ticks_slept="" cycles_per_tick=""
    for run in $(seq 1 "$GUEST_RUNS_AB"); do
        line="$(measure_one "$IMAGE" "candidate run $run")"
        c_sys="$(pick "$line" syscall)"
        c_yld="$(pick "$line" yield)"
        c_spn="$(pick "$line" spawn)"
        cand_sys+=("$c_sys"); cand_yld+=("$c_yld"); cand_spn+=("$c_spn")
        [ -z "$free_boot" ] && free_boot="$(pick "$line" free_boot)"
        free_now="$(pick "$line" free_now)"
        [ -z "$ticks_slept" ] && ticks_slept="$(pick "$line" ticks)"
        [ -z "$cycles_per_tick" ] && cycles_per_tick="$(pick "$line" cpt)"

        line="$(measure_one "$CONTROL" "control run $run")"
        k_sys="$(pick "$line" syscall)"
        k_yld="$(pick "$line" yield)"
        k_spn="$(pick "$line" spawn)"
        ctrl_sys+=("$k_sys"); ctrl_yld+=("$k_yld"); ctrl_spn+=("$k_spn")

        # Pair the two adjacent boots: a slow host drags both sides down
        # together, so the per-pair ratio is what the gate compares. A real
        # regression lifts every pair; host noise scatters around 1000.
        if [ "${k_sys:-0}" -le 0 ] || [ "${k_yld:-0}" -le 0 ] || [ "${k_spn:-0}" -le 0 ]; then
            fail "guest benchmark: control metrics are not positive (see $OUT)"
        fi
        sys_ratios+=("$(( c_sys * 1000 / k_sys ))")
        yld_ratios+=("$(( c_yld * 1000 / k_yld ))")
        spn_ratios+=("$(( c_spn * 1000 / k_spn ))")
    done

    syscall_cyc="$(median "${cand_sys[@]}")"
    yield_cyc="$(median "${cand_yld[@]}")"
    spawn_cyc="$(median "${cand_spn[@]}")"
    ctrl_syscall="$(median "${ctrl_sys[@]}")"
    ctrl_yield="$(median "${ctrl_yld[@]}")"
    ctrl_spawn="$(median "${ctrl_spn[@]}")"
    runs_done="${#cand_sys[@]}"

    # Gate on the median per-pair ratio (1000 = parity).
    syscall_ratio="$(median "${sys_ratios[@]}")"
    yield_ratio="$(median "${yld_ratios[@]}")"
    spawn_ratio="$(median "${spn_ratios[@]}")"

    for name in ticks_slept syscall_cyc yield_cyc spawn_cyc free_boot free_now cycles_per_tick; do
        eval "v=\$$name"
        [ -n "$v" ] || fail "guest benchmark: candidate PERF output is missing $name (see $OUT)"
    done
    for pair in ctrl_syscall:syscall ctrl_yield:yield ctrl_spawn:spawn; do
        eval "v=\$${pair%%:*}"
        [ -n "$v" ] || fail "guest benchmark: control PERF output is missing ${pair##*:} (see $OUT)"
    done

    echo "  samples:         $runs_done pairs (median per-pair ratio is compared)"
else
    # ---- baseline mode ---------------------------------------------------
    echo "  guest benchmark: profile $MV_PROFILE, ${MEM_MB} MB"
    echo "  image:           $IMAGE"

    raw=""
    for run in $(seq 1 "$GUEST_RUNS"); do
        raw="${raw}$(measure_one "$IMAGE" "candidate run $run")
"
    done
    cand="$(printf '%s' "$raw" | best_of)"

    syscall_cyc="$(pick "$cand" syscall)"
    yield_cyc="$(pick "$cand" yield)"
    spawn_cyc="$(pick "$cand" spawn)"
    free_boot="$(pick "$cand" free_boot)"
    free_now="$(pick "$cand" free_now)"
    ticks_slept="$(pick "$cand" ticks)"
    cycles_per_tick="$(pick "$cand" cpt)"
    runs_done="$(pick "$cand" runs)"

    for name in ticks_slept syscall_cyc yield_cyc spawn_cyc free_boot free_now cycles_per_tick; do
        eval "v=\$$name"
        [ -n "$v" ] || fail "guest benchmark: PERF output is missing $name (see $OUT)"
    done
    echo "  samples:         $runs_done (best of each metric is compared)"
fi

# --- portable sanity: the numbers have to be numbers ---------------------
if [ "$ticks_slept" -lt 49 ] || [ "$ticks_slept" -gt 60 ]; then
    fail "guest benchmark: calibration sleep consumed $ticks_slept ticks, expected ~50"
fi
if [ "$syscall_cyc" -lt 50 ] || [ "$syscall_cyc" -gt 200000 ]; then
    fail "guest benchmark: syscall cost $syscall_cyc cycles is not plausible"
fi
if [ "$yield_cyc" -lt "$syscall_cyc" ]; then
    fail "guest benchmark: a yield ($yield_cyc) cannot be cheaper than a syscall ($syscall_cyc)"
fi

# --- footprint -----------------------------------------------------------
# Not a baseline: the roadmap states a limit, so it is checked as one. Reserved
# is what the kernel claimed at boot (image, page tables, bitmap, tag array),
# and "now" is the same figure because the harness has allocated nothing.
reserved_kb=$(( (MEM_MB * 256 - free_boot) * 4 ))
if [ "$free_now" -gt "$free_boot" ]; then
    fail "guest benchmark: free frames grew from $free_boot to $free_now"
fi
printf '  %-34s %s KB reserved (limit %s KB)\n' "footprint" "$reserved_kb" "$FOOTPRINT_LIMIT_KB"
if [ "$reserved_kb" -gt "$FOOTPRINT_LIMIT_KB" ]; then
    fail "guest benchmark: ${reserved_kb} KB reserved exceeds the ${FOOTPRINT_LIMIT_KB} KB gate"
fi

# --- record --------------------------------------------------------------
if [ -z "$CONTROL" ] && { [ "$UPDATE" = "1" ] || [ ! -f "$BASELINE" ]; }; then
    {
        echo "# guest metrics for machine profile '$MV_PROFILE' (${MEM_MB} MB)"
        echo "# recorded by tests/bench_guest.sh --update on $(date -u +%Y-%m-%dT%H:%M:%SZ)"
        echo "# cycles are TSC cycles; the TSC rate is not published until M2"
        echo "ticks_slept=$ticks_slept"
        echo "cycles_per_tick=$cycles_per_tick"
        echo "syscall_cyc=$syscall_cyc"
        echo "yield_cyc=$yield_cyc"
        echo "spawn_cyc=$spawn_cyc"
        echo "free_pages_boot=$free_boot"
        echo "reserved_kb=$reserved_kb"
    } > "$BASELINE"
    echo "  baseline recorded: $BASELINE"
    [ "$UPDATE" = "1" ] && exit 0
fi

# --- compare -------------------------------------------------------------
failures=0
compare_value() {
    local label="$1" now="$2" was="$3" ref="$4" tol="$5"
    if [ -z "$was" ]; then
        printf '  %-34s %s (no %s)\n' "$label" "$now" "$ref"
        return 0
    fi
    # integer arithmetic: now*10 > was*tol (tol is 15 for 1.5, 20 for 2.0)
    local tol10=${tol/./}
    local limit=$(( was * tol10 / 10 ))
    if [ "$now" -gt "$limit" ]; then
        printf '  %-34s %s  REGRESSED (%s %s, limit %s)\n' "$label" "$now" "$ref" "$was" "$limit"
        failures=$((failures + 1))
    else
        printf '  %-34s %s  (%s %s)\n' "$label" "$now" "$ref" "$was"
    fi
}

if [ -n "$CONTROL" ]; then
    echo "  A/B comparison against control image (median per-pair ratio, 1000 = parity)"
    printf '  %-34s candidate %s vs control %s cycles\n' "median syscall" "$syscall_cyc" "$ctrl_syscall"
    printf '  %-34s candidate %s vs control %s cycles\n' "median yield" "$yield_cyc" "$ctrl_yield"
    printf '  %-34s candidate %s vs control %s cycles\n' "median fork+exec+wait" "$spawn_cyc" "$ctrl_spawn"
    compare_value "syscall cycles ratio" "$syscall_ratio" "1000" "control" "$TOL_SYSCALL"
    compare_value "yield cycles ratio" "$yield_ratio" "1000" "control" "$TOL_YIELD"
    compare_value "fork+exec+wait ratio" "$spawn_ratio" "1000" "control" "$TOL_SPAWN"

    if [ "$failures" -ne 0 ]; then
        fail "guest benchmark: $failures metric(s) regressed against the control image"
    fi
    verify_source_unchanged
    echo "  PASS  guest latency and footprint within control image tolerances ($MV_PROFILE)"
else
    base() {
        sed -n "s/^$1=\([0-9][0-9]*\).*/\1/p" "$BASELINE" | head -1
    }
    compare_value "syscall cycles" "$syscall_cyc" "$(base syscall_cyc)" "baseline" "$TOL_SYSCALL"
    compare_value "yield cycles" "$yield_cyc" "$(base yield_cyc)" "baseline" "$TOL_YIELD"
    compare_value "fork+exec+wait cycles" "$spawn_cyc" "$(base spawn_cyc)" "baseline" "$TOL_SPAWN"

    if [ "$failures" -ne 0 ]; then
        fail "guest benchmark: $failures metric(s) regressed against $BASELINE"
    fi
    verify_source_unchanged
    echo "  PASS  guest latency and footprint within baseline ($MV_PROFILE)"
fi

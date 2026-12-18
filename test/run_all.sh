#!/usr/bin/env bash
# Round-trip every test program at every optimization (-O0..2) and debug (-g0..2) level.
#
#   compile -> decompile -> recompile -> run original and decompiled source, compare output
#
# A file whose first five lines contain "luaudec-test: compile-only" is only checked for
# recompilation (it needs globals such as `game` that the plain luau VM does not provide).
# Decompiled output that contains a "luaudec:" fallback comment counts as a failure too.
#
# Usage: test/run_all.sh [-v] [-k] [file.luau ...]
#   -v  print the diff / error for each failure
#   -k  keep going quietly (default prints only failures and a summary)
# Environment overrides: LUAU_COMPILE, LUAU, LUAUDEC, OPTS ("0 1 2"), DEBUGS ("0 1 2"), JOBS (parallel files)

set -u
cd "$(dirname "$0")/.."

VERBOSE=0
FILES=()
for arg in "$@"; do
    case "$arg" in
        -v) VERBOSE=1 ;;
        -k) ;;
        *) FILES+=("$arg") ;;
    esac
done
if [ ${#FILES[@]} -eq 0 ]; then
    FILES=(test/hello.luau test/prologue.luau test/samples/*.luau test/probes/*.luau test/regress/*.luau)
fi

find_bin() {
    if [ -n "$1" ] && [ -x "$1" ]; then echo "$1"; return; fi
    shift
    for c in "$@"; do
        if [ -x "$c" ]; then echo "$c"; return; fi
    done
}
LUAU_COMPILE=$(find_bin "${LUAU_COMPILE:-}" build/third_party/luau/luau-compile.exe build/third_party/luau/luau-compile \
    build/third_party/luau/Release/luau-compile.exe third_party/luau/build/luau-compile)
LUAU=$(find_bin "${LUAU:-}" build/third_party/luau/luau.exe build/third_party/luau/luau \
    build/third_party/luau/Release/luau.exe third_party/luau/build/luau)
LUAUDEC=$(find_bin "${LUAUDEC:-}" build/luaudec.exe build/luaudec build/Release/luaudec.exe)
for v in LUAU_COMPILE LUAU LUAUDEC; do
    if [ -z "${!v}" ]; then
        echo "error: could not find $v binary (set the $v environment variable)" >&2
        exit 2
    fi
done

OPTS=${OPTS:-"0 1 2"}
DEBUGS=${DEBUGS:-"0 1 2"}
WORK=build/roundtrip
mkdir -p "$WORK"
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 4)}

# Several files: run one worker per file in parallel, then print their results in order.
if [ -z "${RUN_ALL_WORKER:-}" ] && [ ${#FILES[@]} -gt 1 ] && [ "$JOBS" -gt 1 ]; then
    RES="$WORK/results.$$"
    mkdir -p "$RES"
    flags=()
    [ $VERBOSE -eq 1 ] && flags+=(-v)
    i=0
    for src in "${FILES[@]}"; do
        [ -f "$src" ] || continue
        while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n; done
        RUN_ALL_WORKER=1 LUAU_COMPILE="$LUAU_COMPILE" LUAU="$LUAU" LUAUDEC="$LUAUDEC" \
            bash "$0" "${flags[@]}" "$src" > "$RES/$(printf %05d $i).txt" 2>&1 &
        i=$((i + 1))
    done
    wait
    pass=0
    fail=0
    for f in "$RES"/*.txt; do
        sed '/^passed: /d; /^$/d' "$f"
        p=$(sed -n 's/^passed: \([0-9]*\).*/\1/p' "$f")
        q=$(sed -n 's/.*failed: \([0-9]*\)/\1/p' "$f")
        pass=$((pass + ${p:-0}))
        fail=$((fail + ${q:-1}))
    done
    rm -rf "$RES"
    echo
    echo "passed: $pass  failed: $fail"
    [ $fail -eq 0 ]
    exit
fi

pass=0
fail=0
failures=()

report() {
    # $1 = label, $2 = reason, $3 = details
    fail=$((fail + 1))
    failures+=("$1: $2")
    echo "FAIL $1: $2"
    if [ $VERBOSE -eq 1 ] && [ -n "$3" ]; then
        echo "$3" | head -40 | sed 's/^/    /'
    fi
}

for src in "${FILES[@]}"; do
    [ -f "$src" ] || continue
    name=$(echo "$src" | sed 's#^test/##; s#/#_#g; s#\.luau$##')
    compile_only=0
    if head -5 "$src" | grep -q "luaudec-test: compile-only"; then compile_only=1; fi

    for O in $OPTS; do
        # reference output depends only on the optimization level
        ref_out=""
        ref_rc=0
        if [ $compile_only -eq 0 ]; then
            ref_out=$(timeout 20 "$LUAU" -O$O "$src" 2>&1 | tr -d '\r' | sed -E 's/\.luau:[0-9]+/.luau:N/g; s/0x[0-9a-fA-F]{8,}/0xADDR/g')
            ref_rc=${PIPESTATUS[0]}
        fi
        for G in $DEBUGS; do
            label="$name -O$O -g$G"
            bin="$WORK/$name.O$O.g$G.luauc"
            dec="$WORK/$name.O$O.g$G.dec.luau"
            if ! "$LUAU_COMPILE" --binary -O$O -g$G "$src" > "$bin" 2> "$WORK/$name.O$O.g$G.err"; then
                report "$label" "original does not compile" "$(cat "$WORK/$name.O$O.g$G.err")"
                continue
            fi
            timeout 20 "$LUAUDEC" --no-header "$bin" > "$dec" 2> "$WORK/$name.O$O.g$G.err"
            rc=$?
            # 3: decompiled with fallback comments (reported below)
            if [ $rc -ne 0 ] && [ $rc -ne 3 ]; then
                report "$label" "luaudec failed (rc=$rc)" "$(cat "$WORK/$name.O$O.g$G.err")"
                continue
            fi
            if grep -q "luaudec:" "$dec"; then
                report "$label" "fallback in output" "$(grep -n "luaudec:" "$dec")"
                continue
            fi
            if ! "$LUAU_COMPILE" --binary -O$O "$dec" > /dev/null 2> "$WORK/$name.O$O.g$G.err"; then
                report "$label" "decompiled output does not compile" "$(cat "$WORK/$name.O$O.g$G.err")"
                continue
            fi
            if [ $compile_only -eq 0 ]; then
                dec_out=$(timeout 20 "$LUAU" -O$O "$dec" 2>&1 | tr -d '\r' | sed -E "s#$dec#$src#g; s/\.luau:[0-9]+/.luau:N/g; s/0x[0-9a-fA-F]{8,}/0xADDR/g")
                dec_rc=${PIPESTATUS[0]}
                if [ "$ref_out" != "$dec_out" ] || [ "$ref_rc" != "$dec_rc" ]; then
                    report "$label" "output differs (rc $ref_rc vs $dec_rc)" "$(diff <(echo "$ref_out") <(echo "$dec_out"))"
                    continue
                fi
            fi
            pass=$((pass + 1))
        done
    done
done

echo
echo "passed: $pass  failed: $fail"
[ $fail -eq 0 ]

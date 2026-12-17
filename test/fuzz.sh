#!/usr/bin/env bash
# Run the mutation fuzzer over the round-trip corpus with several seeds and keep every input that
# crashes or hangs the decompiler in build/fuzz/found/.
#
# Usage: test/fuzz.sh [seeds] [iterations per seed]
# Environment: FUZZ (path to luaudec-fuzz; a build with -D_GLIBCXX_DEBUG or sanitizers finds more)
#
# The corpus is the bytecode test/run_all.sh leaves in build/roundtrip/; run that first.

set -u
cd "$(dirname "$0")/.."

SEEDS=${1:-20}
ITER=${2:-2000}
FUZZ=${FUZZ:-}
for c in "$FUZZ" build-dbg/luaudec-fuzz.exe build-dbg/luaudec-fuzz build/luaudec-fuzz.exe build/luaudec-fuzz; do
    if [ -n "$c" ] && [ -x "$c" ]; then FUZZ=$c; break; fi
done
if [ -z "$FUZZ" ] || [ ! -x "$FUZZ" ]; then
    echo "error: luaudec-fuzz not found (set FUZZ)" >&2
    exit 2
fi

corpus=(build/roundtrip/*.luauc)
if [ ! -e "${corpus[0]}" ]; then
    echo "error: no corpus in build/roundtrip; run test/run_all.sh first" >&2
    exit 2
fi

mkdir -p build/fuzz/found
found=0
for seed in $(seq 1 "$SEEDS"); do
    cur=build/fuzz/current-$seed.luauc
    timeout 300 "$FUZZ" -n "$ITER" -s "$seed" -o "$cur" "${corpus[@]}" > /dev/null 2>&1
    rc=$?
    if [ $rc -ne 0 ]; then
        found=$((found + 1))
        kind=crash
        [ $rc -eq 124 ] && kind=hang
        dest=build/fuzz/found/$kind-seed$seed.luauc
        mv "$cur" "$dest"
        echo "seed $seed: $kind (rc=$rc) -> $dest"
    fi
done
echo "seeds: $SEEDS, findings: $found"
[ $found -eq 0 ]

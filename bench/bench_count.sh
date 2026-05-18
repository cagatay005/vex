#!/usr/bin/env bash
# Compare `vex count` kernels against `wc -l` on a warm page cache.
# Usage: bench/bench_count.sh <file> [runs]
set -euo pipefail

file=${1:?usage: bench_count.sh <file> [runs]}
runs=${2:-7}
vex=${VEX_BIN:-build/src/vex}

best_ms() {
    local best=""
    for _ in $(seq "$runs"); do
        local start end ms
        start=$(date +%s%N)
        "$@" >/dev/null 2>&1
        end=$(date +%s%N)
        ms=$(( (end - start) / 1000000 ))
        if [[ -z $best || $ms -lt $best ]]; then best=$ms; fi
    done
    echo "$best"
}

bytes=$(stat -c %s "$file")
cat "$file" >/dev/null # warm the page cache

printf "%-14s %10s %12s\n" "tool" "best(ms)" "GiB/s"
report() {
    local name=$1 ms=$2
    local gibs
    gibs=$(awk -v b="$bytes" -v ms="$ms" 'BEGIN { if (ms == 0) ms = 1; printf "%.2f", b / 1073741824 / (ms / 1000) }')
    printf "%-14s %10s %12s\n" "$name" "$ms" "$gibs"
}

report "wc -l" "$(best_ms wc -l "$file")"
for isa in scalar sse2 avx2; do
    report "vex/$isa" "$(best_ms "$vex" count --isa=$isa "$file")"
done

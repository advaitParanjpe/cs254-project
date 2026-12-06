#!/usr/bin/env bash
set -euo pipefail
if [[ ! -f config.mk || ! -d hw/unittest/cmu_sequencer ]]; then
    echo "Run from a configured Vortex build directory." >&2
    exit 1
fi
mkdir -p cmu-results
run_case() {
    local label="$1"
    shift
    local log="cmu-results/sequencer-${label}.log"
    if ! make -C hw/unittest/cmu_sequencer run THREADS="${CMU_BUILD_JOBS:-4}" OBJCACHE= \
        OPTS="$PWD/cmu-results/sequencer-${label}" "$@" > "$log" 2>&1; then
        cat "$log" >&2
        exit 1
    fi
    cmp "cmu-results/sequencer-${label}-rtl.csv" "cmu-results/sequencer-${label}-model.csv"
    grep 'PASS:' "$log"
}
run_case reference QUEUE_DEPTH=4 TILE_M=128 TILE_N=64 TILE_K=64 SPAD_SIZE=65536 ACC_SIZE=32768
run_case rectangular QUEUE_DEPTH=2 TILE_M=32 TILE_N=32 TILE_K=64 SPAD_SIZE=32768 ACC_SIZE=8192
run_case single QUEUE_DEPTH=8 TILE_M=16 TILE_N=16 TILE_K=16 SPAD_SIZE=4096 ACC_SIZE=1024

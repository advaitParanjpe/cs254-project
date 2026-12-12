#!/usr/bin/env bash
set -euo pipefail

if [[ ! -f config.mk || ! -d hw/unittest/cmu_cmd ]]; then
    echo "Run from a configured Vortex build directory." >&2
    exit 1
fi

mkdir -p cmu-results
for clients in 1 2 3 4; do
    log="cmu-results/clients-${clients}.log"
    make -C hw/unittest/cmu_cmd clean > "$log" 2>&1
    if ! make -C hw/unittest/cmu_cmd run \
        CLIENTS="$clients" THREADS="${CMU_BUILD_JOBS:-4}" OBJCACHE= >> "$log" 2>&1; then
        cat "$log" >&2
        exit 1
    fi
    grep 'PASS:' "$log"
done

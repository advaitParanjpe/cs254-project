#!/usr/bin/env bash
set -euo pipefail
if [[ ! -f config.mk || ! -d hw/unittest/cmu_operand_ingress ]]; then
    echo "Run from a configured Vortex build directory." >&2
    exit 1
fi
mkdir -p cmu-results
log=cmu-results/operand-ingress.log
if ! make -C hw/unittest/cmu_operand_ingress run THREADS="${CMU_BUILD_JOBS:-4}" OBJCACHE= \
    OPTS="$PWD/cmu-results/operand-ingress" > "$log" 2>&1; then
    cat "$log" >&2
    exit 1
fi
cmp cmu-results/operand-ingress-rtl.csv cmu-results/operand-ingress-model.csv
grep 'PASS:' "$log"

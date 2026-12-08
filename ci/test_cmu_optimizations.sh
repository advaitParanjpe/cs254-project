#!/usr/bin/env bash
set -euo pipefail
if [[ ! -f config.mk || ! -d hw/unittest/cmu_epilogue ]]; then
    echo "Run from a configured Vortex build directory." >&2
    exit 1
fi
mkdir -p cmu-optimization-units
for window in 1 3 8; do
    log="cmu-optimization-units/window-${window}.log"
    make -C hw/unittest/cmu_write_window clean > "$log" 2>&1
    make -C hw/unittest/cmu_write_window run THREADS="${CMU_BUILD_JOBS:-4}" \
        OBJCACHE= CONFIGS="-DVX_CFG_CMU_WRITE_WINDOW=$window" >> "$log" 2>&1
    grep 'PASS:' "$log"
done
log="cmu-optimization-units/epilogue.log"
make -C hw/unittest/cmu_epilogue clean > "$log" 2>&1
make -C hw/unittest/cmu_epilogue run THREADS="${CMU_BUILD_JOBS:-4}" \
    OBJCACHE= CONFIGS=-DVX_CFG_CMU_EPILOGUE_ENABLE >> "$log" 2>&1
grep 'PASS:' "$log"
for mode in disabled enabled; do
    flags=""
    if [[ "$mode" == enabled ]]; then
        flags="-DVX_CFG_CMU_PREFETCH_ENABLE -DVX_CFG_CMU_EPILOGUE_ENABLE"
    fi
    CONFIGS="$flags" bash ci/test_cmu_cmd.sh | tee "cmu-optimization-units/command-${mode}.log"
done

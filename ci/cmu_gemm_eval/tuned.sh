#!/usr/bin/env bash
# Tuned Hopper-style kernel (${APP:-sgemm_tcu_wg_tuned}) on the v3.0 tree, Hopper config.
# Usage: tuned.sh <size> [perfclass] [extra -D flags, e.g. "-DKS=32 -DWM=8 -DWN=1"]
set -u
export LOGSET=${LOGSET:-v30}
source "$(dirname "$0")/common.sh"
SZ=$1; PERF=${2:-11}; EXTRA=${3:-}
COMMON="-DVX_CFG_NUM_THREADS=8 -DVX_CFG_NUM_WARPS=8 -DVX_CFG_ISSUE_WIDTH=1 -DVX_CFG_L2_ENABLE -DVX_CFG_L2_SIZE=524288 -DVX_CFG_EXT_TCU_ENABLE -DITYPE=fp16 -DOTYPE=fp32 -DPERF_ENABLE"
CFG="-DVX_CFG_NUM_CORES=4 -DVX_CFG_SOCKET_SIZE=4 -DVX_CFG_NUM_ICACHES=4 -DVX_CFG_NUM_DCACHES=4 -DVX_CFG_LMEM_LOG_SIZE=15 -DVX_CFG_TCU_FEDP2K -DVX_CFG_EXT_DXA_ENABLE -DWGMMA_NRC=${NRC:-16} ${MODE:--DWGMMA_SS} $COMMON $EXTRA"
B=$W/${BUILD:-build_hopper}
[ -f "$B/config.mk" ] || { mkdir -p "$B" && (cd "$B" && "$W/configure" --xlen=32 --tooldir="$TOOLDIR" > /dev/null && make -s software > /dev/null 2>&1); }
# regenerate config headers when VX_config.toml changed after configure
if [ "$W/VX_config.toml" -nt "$B/sw/VX_config.h" ]; then
  (cd "$B" && "$W/configure" --xlen=32 --tooldir="$TOOLDIR" > /dev/null)
fi
L=$P8_LOGS/$LOGSET/tuned
mkdir -p "$L" "$B/tests/regression/${APP:-sgemm_tcu_wg_tuned}"
cp "$W/tests/regression/${APP:-sgemm_tcu_wg_tuned}/Makefile" "$B/tests/regression/${APP:-sgemm_tcu_wg_tuned}/"
cd "$B" || exit 1
TAG=${APP:+_${APP}}${BUILD:+_${BUILD}}${NRC:+_NRC$NRC}${MODE:-}${EXTRA}; TAG=${TAG// /}; TAG=${TAG//-D/_}
log=$L/tuned_m${SZ}${TAG}_p${PERF}.log
export VORTEX_PROFILING=$PERF
make -C sw/runtime/stub > /dev/null 2>&1
# kernel and host binaries depend on the -D knobs, so rebuild them every time
make -C tests/regression/${APP:-sgemm_tcu_wg_tuned} clean > /dev/null 2>&1
CONFIGS="$CFG" make -C tests/regression/${APP:-sgemm_tcu_wg_tuned} runtime-simx > "$log" 2>&1 \
  && OPTS="-m$SZ -n$SZ -k$SZ" CONFIGS="$CFG" VORTEX_CP_POLL_TIMEOUT_S=${CP_TIMEOUT:-0} timeout ${RUN_TIMEOUT:-7200} make -C tests/regression/${APP:-sgemm_tcu_wg_tuned} run-simx >> "$log" 2>&1
rc=$?
echo "exit=$rc log=$log"
grep -E "^CTA tile|^smem:|^PERF: (instrs|tcu|dxa)|^PASSED|^FAILED|errors!|^Error|^reference drift" "$log" | head

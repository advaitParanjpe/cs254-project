#!/usr/bin/env bash
# SimX vs. rtlsim on one core for the tuned Hopper-style kernel, with the
# Hopper-style per-core settings, B-row prefetch off and on.
set -u
export LOGSET=${LOGSET:-v30}
source "$(dirname "$0")/common.sh"
setup_build "1c_tuned"

BASE="-DVX_CFG_NUM_CORES=1 -DVX_CFG_SOCKET_SIZE=1 -DVX_CFG_NUM_THREADS=8 -DVX_CFG_NUM_WARPS=8 -DVX_CFG_ISSUE_WIDTH=1 -DVX_CFG_LMEM_LOG_SIZE=15 -DVX_CFG_L2_ENABLE -DVX_CFG_L2_SIZE=524288 -DVX_CFG_TCU_FEDP2K -DVX_CFG_EXT_DXA_ENABLE -DVX_CFG_EXT_TCU_ENABLE -DVX_CFG_DISPATCH_QUEUE_SIZE=8 -DITYPE=fp16 -DOTYPE=fp32 -DWGMMA_NRC=32 -DWGMMA_SS -DGROUP_M=1 -DPERF_ENABLE"
OPTS="-m64 -n128 -k128"

L0=$L
for pf in "" "-DVX_CFG_TCU_BPREFETCH_ENABLE -DVX_CFG_TCU_BPREFETCH_DEPTH=1" "-DVX_CFG_TCU_BPREFETCH_ENABLE -DVX_CFG_TCU_BPREFETCH_DEPTH=2"; do
  d=${pf##*DEPTH=}
  L=$L0${pf:+_pf$d}          # separate logs: off / depth 1 / depth 2
  mkdir -p "$L"
  for drv in simx rtlsim; do
    run $drv sgemm_tcu_wg_tuned "$BASE $pf" "$OPTS" 11
  done
done
echo "[$(date +%T)] 1c_tuned done" >> "$L0/progress.txt"

#!/usr/bin/env bash
# Final baseline runs with the frozen hardware (cmu_design.md 8.2):
# dispatch queue 8 in every core; Hopper-style adds the 2-row B prefetch and
# runs the tuned kernel. Usage: final_baselines.sh hopper|volta
# MEM_CLOCK_RATIO=<core MHz / DRAM MHz> sets SimX's DRAM clock against the core
# (default 1: HBM2 ticked once per core cycle); 0.4 = 400 MHz core, 1 GHz HBM2.
set -u
export LOGSET=${LOGSET:-v30final}
source "$(dirname "$0")/common.sh"

COMMON="-DVX_CFG_NUM_THREADS=8 -DVX_CFG_NUM_WARPS=8 -DVX_CFG_ISSUE_WIDTH=1 -DVX_CFG_L2_ENABLE -DVX_CFG_L2_SIZE=524288 -DVX_CFG_EXT_TCU_ENABLE -DVX_CFG_DISPATCH_QUEUE_SIZE=8 -DITYPE=fp16 -DOTYPE=fp32 -DPERF_ENABLE"
case $1 in
  hopper)
    APP=sgemm_tcu_wg_tuned
    CFG="-DVX_CFG_NUM_CORES=4 -DVX_CFG_SOCKET_SIZE=4 -DVX_CFG_NUM_ICACHES=4 -DVX_CFG_NUM_DCACHES=4 -DVX_CFG_LMEM_LOG_SIZE=15 -DVX_CFG_TCU_FEDP2K -DVX_CFG_EXT_DXA_ENABLE -DVX_CFG_TCU_BPREFETCH_ENABLE -DVX_CFG_TCU_BPREFETCH_DEPTH=2 -DWGMMA_NRC=32 -DWGMMA_SS $COMMON"
    PERFS="1 7 11 16"
    ;;
  volta)
    APP=sgemm2_tcu
    CFG="-DVX_CFG_NUM_CORES=8 -DVX_CFG_SOCKET_SIZE=4 -DVX_CFG_NUM_ICACHES=4 -DVX_CFG_NUM_DCACHES=4 -DVX_CFG_LMEM_LOG_SIZE=14 $COMMON"
    PERFS="1 7 11"
    ;;
  *) echo "usage: $0 hopper|volta"; exit 1 ;;
esac
CFG="$CFG${MEM_CLOCK_RATIO:+ -DMEM_CLOCK_RATIO=$MEM_CLOCK_RATIO}"

setup_build "${1}q8${MEM_CLOCK_RATIO:+_m$MEM_CLOCK_RATIO}"
for opts in "-m256 -n256 -k256" "-m512 -n512 -k512" "-m1024 -n1024 -k1024"; do
  for perf in $PERFS; do
    run simx "$APP" "$CFG" "$opts" $perf
  done
done
echo "[$(date +%T)] $1 done" >> "$L/progress.txt"

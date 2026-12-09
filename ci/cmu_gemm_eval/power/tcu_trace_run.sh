#!/bin/bash
# RTL simulation (rtlsim) of the Hopper-style socket running the tuned kernel,
# with tcu_tracer.sv bound in, for gate-level power of the baseline tensor unit
# (cmu_design.md 8.7). Same configuration as final_baselines.sh hopper at the
# real HBM2 clock ratio, plus the dot-product type. The model writes one port
# trace per core (and per HardFloat dot product) into the test's tcu_trace/,
# moved afterwards to $P8_TRACES/<type>_<size>. MEM_CLOCK_RATIO defaults to
# $P8_MHZ / 1000 (core against 1 GHz HBM2); build and logs are
# hopper_pwr_<type>_m<ratio>.
# Usage: tcu_trace_run.sh tfr|bhf [size, default 256]
set -u
TYPE=$1; N=${2:-256}
HERE=$(cd "$(dirname "$0")" && pwd)
export LOGSET=${LOGSET:-v30pwr}
source "$HERE/../common.sh"
RATIO=${MEM_CLOCK_RATIO:-$(awk "BEGIN{print $P8_MHZ/1000}")}
COMMON="-DVX_CFG_NUM_THREADS=8 -DVX_CFG_NUM_WARPS=8 -DVX_CFG_ISSUE_WIDTH=1 -DVX_CFG_L2_ENABLE -DVX_CFG_L2_SIZE=524288 -DVX_CFG_EXT_TCU_ENABLE -DVX_CFG_DISPATCH_QUEUE_SIZE=8 -DITYPE=fp16 -DOTYPE=fp32 -DPERF_ENABLE"
CFG="-DVX_CFG_NUM_CORES=4 -DVX_CFG_SOCKET_SIZE=4 -DVX_CFG_NUM_ICACHES=4 -DVX_CFG_NUM_DCACHES=4 -DVX_CFG_LMEM_LOG_SIZE=15 -DVX_CFG_TCU_FEDP2K -DVX_CFG_EXT_DXA_ENABLE -DVX_CFG_TCU_BPREFETCH_ENABLE -DVX_CFG_TCU_BPREFETCH_DEPTH=2 -DWGMMA_NRC=32 -DWGMMA_SS $COMMON -DMEM_CLOCK_RATIO=$RATIO -DVX_CFG_TCU_TYPE=${TYPE^^}"
TRACES=$P8_TRACES
export RTL_EXTRA_SRCS=$HERE/tcu_tracer.sv
setup_build "hopper_pwr_${TYPE}_m$RATIO"
T=$B/tests/regression/sgemm_tcu_wg_tuned/tcu_trace
rm -rf "$T"; mkdir -p "$T"
run rtlsim sgemm_tcu_wg_tuned "$CFG" "-m$N -n$N -k$N" 0
D=$TRACES/${TYPE}_$N; rm -rf "$D"; mkdir -p "$TRACES"; mv "$T" "$D"
grep -E "PASSED|FAILED|cycles|instrs" "$L/rtlsim_sgemm_tcu_wg_tuned_-m$N-n$N-k${N}_p0.log" | tail -5
ls -la "$D" | head; du -sh "$D"

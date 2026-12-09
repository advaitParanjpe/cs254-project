#!/usr/bin/env bash
# Debug-trace one small tuned-kernel run (1 core, prefetch on) in SimX and rtlsim
# to compare B tile-buffer read timing. Logs in $P8_LOGS/v30/dbg/.
set -u
source "$(dirname "$0")/env.sh"
W=$P8_TREE
B=$W/build_1c_dbg
L=$P8_LOGS/v30/dbg
mkdir -p "$B" "$L"
[ -f "$B/config.mk" ] || (cd "$B" && "$W/configure" --xlen=32 --tooldir="$TOOLDIR" > /dev/null && make -s software > /dev/null 2>&1)
CFG="-DVX_CFG_NUM_CORES=1 -DVX_CFG_SOCKET_SIZE=1 -DVX_CFG_NUM_THREADS=8 -DVX_CFG_NUM_WARPS=8 -DVX_CFG_ISSUE_WIDTH=1 -DVX_CFG_LMEM_LOG_SIZE=15 -DVX_CFG_L2_ENABLE -DVX_CFG_L2_SIZE=524288 -DVX_CFG_TCU_FEDP2K -DVX_CFG_EXT_DXA_ENABLE -DVX_CFG_EXT_TCU_ENABLE -DVX_CFG_DISPATCH_QUEUE_SIZE=8 -DVX_CFG_TCU_BPREFETCH_ENABLE -DITYPE=fp16 -DOTYPE=fp32 -DWGMMA_NRC=32 -DWGMMA_SS -DGROUP_M=1 -DPERF_ENABLE"
cd "$B" || exit 1
export VORTEX_PROFILING=11
for drv in simx rtlsim; do
  make -C sw/runtime/stub > /dev/null 2>&1
  CONFIGS="$CFG" DEBUG=3 make -C tests/regression/sgemm_tcu_wg_tuned "runtime-$drv" > "$L/build_$drv.log" 2>&1
  OPTS="-m32 -n64 -k64" CONFIGS="$CFG" DEBUG=3 timeout 3600 make -C tests/regression/sgemm_tcu_wg_tuned "run-$drv" > "$L/$drv.log" 2>&1
  echo "$drv exit=$?" >> "$L/done.txt"
done

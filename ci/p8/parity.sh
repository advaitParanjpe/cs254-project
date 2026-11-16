#!/usr/bin/env bash
# SimX vs. rtlsim cycle parity for the tuned Hopper-style kernel on one core
# (Hopper-style per-core settings, dispatch queue 8), with the B-row prefetch
# off, at depth 1 and at depth 2. Size 64 x 128 x 128: 4 CTAs of 2 K stages.
#
# Usage: ci/p8/parity.sh
set -u
source "$(dirname "$0")/common.sh"

ONE="-DVX_CFG_NUM_CORES=1 -DVX_CFG_SOCKET_SIZE=1 -DVX_CFG_LMEM_LOG_SIZE=15 -DVX_CFG_TCU_FEDP2K -DVX_CFG_EXT_DXA_ENABLE"
BASE="$ONE $QUEUE8 $TUNED -DGROUP_M=1 $COMMON"
OPTS="-m64 -n128 -k128"

setup_build parity
L0=$L
printf '%-14s %12s %12s %8s\n' "prefetch" "SimX" "rtlsim" "gap"
for mode in off 1 2; do
  case $mode in
    off) pf="" ;;
    *)   pf="-DVX_CFG_TCU_BPREFETCH_ENABLE -DVX_CFG_TCU_BPREFETCH_DEPTH=$mode" ;;
  esac
  L=$L0/pf_$mode
  mkdir -p "$L"
  declare -A cyc=()
  for drv in simx rtlsim; do
    export VORTEX_PROFILING=1
    log=$L/${drv}.log
    make -C sw/runtime/stub > /dev/null 2>&1
    CONFIGS="$BASE $pf" make -C tests/regression/sgemm_tcu_wg_tuned "runtime-$drv" > "$log" 2>&1 \
      && OPTS="$OPTS" CONFIGS="$BASE $pf" timeout "${RUN_TIMEOUT:-7200}" \
           make -C tests/regression/sgemm_tcu_wg_tuned "run-$drv" >> "$log" 2>&1
    grep -q "^PASSED!" "$log" || echo "  $drv with prefetch $mode did not pass, see $log"
    cyc[$drv]=$(grep -m1 "^PERF: instrs=" "$log" | sed 's/.*cycles=\([0-9]*\).*/\1/')
  done
  gap=$(python3 -c "s,r=${cyc[simx]:-0},${cyc[rtlsim]:-0}; print(f'{(s-r)/r:+.1%}' if r else '?')")
  printf '%-14s %12s %12s %8s\n' "$mode" "${cyc[simx]:-?}" "${cyc[rtlsim]:-?}" "$gap"
done
echo "logs: $L0"

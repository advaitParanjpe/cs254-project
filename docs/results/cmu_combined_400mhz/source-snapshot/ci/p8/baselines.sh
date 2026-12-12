#!/usr/bin/env bash
# Baseline GEMM runs for the CS254A Project 8 comparison (SimX).
#
# Usage: ci/p8/baselines.sh <design> [sizes...]
#   hopper        frozen Hopper-style baseline: 4 cores, dispatch queue 8,
#                 2-row B prefetch, tuned kernel sgemm_tcu_wg_tuned
#   volta         frozen Volta-style baseline: 8 cores, dispatch queue 8,
#                 stock kernel sgemm2_tcu
#   hopper-stock  v3.0 defaults, stock kernel sgemm_tcu_wg_dxa
#   volta-stock   v3.0 defaults, stock kernel sgemm2_tcu
# sizes default to "256 512 1024" (M = N = K). PERFS selects the counter
# classes (default: 1 core, 7 memory, 11 tensor unit, 16 DXA for Hopper).
# RESUME=1 skips runs whose log already passed.
set -u
source "$(dirname "$0")/common.sh"

design=${1:-}
shift || true
SIZES=${*:-256 512 1024}
case $design in
  hopper)       APP=sgemm_tcu_wg_tuned; CFG="$HOPPER $QUEUE8 $PREFETCH $TUNED $COMMON";  DEF_PERFS="1 7 11 16" ;;
  volta)        APP=sgemm2_tcu;         CFG="$VOLTA $QUEUE8 $COMMON";                    DEF_PERFS="1 7 11" ;;
  hopper-stock) APP=sgemm_tcu_wg_dxa;   CFG="$HOPPER $STOCK_WG $COMMON";                 DEF_PERFS="1 7 11 16" ;;
  volta-stock)  APP=sgemm2_tcu;         CFG="$VOLTA $COMMON";                            DEF_PERFS="1 7 11" ;;
  *) sed -n '2,15p' "$0"; exit 1 ;;
esac
PERFS=${PERFS:-$DEF_PERFS}

setup_build "$design"
for sz in $SIZES; do
  for perf in $PERFS; do
    run simx "$APP" "$CFG" "$sz" "$perf"
  done
done
echo "[$(date +%T)] $design done" >> "$L/progress.txt"
echo "logs: $L"

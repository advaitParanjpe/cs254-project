#!/bin/bash
# Preliminary equal-MAC sweep: whole GEMMs through the CMU RTL (cmu_gemm
# harness) with the DXA model at several read latencies / reads in flight.
# Usage: [BASE_LATS="256:24 512:23 1024:25"] cmu_gemm_sweep.sh [parallel jobs]
# (logs in $P8_LOGS/cmu_gemm). BASE_LATS: size:L pairs, the baseline's DXA read
# latency at each size (cmu_design.md 8.5).
# Needs the cmu_gemm unit test built in $P8_UNIT/hw/unittest/cmu_gemm.
source "$(dirname "$0")/env.sh"
BIN=$P8_UNIT/hw/unittest/cmu_gemm/cmu_gemm
OUT=$P8_LOGS/cmu_gemm
JOBS=${1:-5}
mkdir -p "$OUT"
{
  # size  inflight  latency
  for s in 1024; do for l in 1 35 60; do echo "$s 8 $l"; done; done
  # baseline DXA line latency per size (LOGSET v30hbm)
  for p in ${BASE_LATS:-256:24 512:23 1024:25}; do echo "${p%%:*} 8 ${p#*:}"; done
  for s in 256 512; do
    for l in 1 20 35 45 60 80 120; do echo "$s 8 $l"; done
    for l in 80 120; do echo "$s 16 $l"; done
  done
} | xargs -P "$JOBS" -L 1 bash -c '
  s=$0; w=$1; l=$2; log='"$OUT"'/gemm_${s}_w${w}_l${l}.log
  [ -f "$log" ] && grep -q "^CSV" "$log" && exit 0
  /usr/bin/time -f "%e s" '"$BIN"' -m $s -n $s -k $s -w $w -l $l > "$log" 2>&1
  echo "$(date +%T) $s w$w l$l: $(grep -h "^PASS\|^FAIL" "$log")"'
echo "M,N,K,inflight,lat,cycles,mac_util,array_busy,first_block,gap_in_tile,gap_across,dxa_bpc" > "$OUT/summary.csv"
grep -h "^CSV" "$OUT"/gemm_*.log | cut -d, -f2- | sort -t, -k1,1n -k4,4n -k5,5n >> "$OUT/summary.csv"
echo SWEEP_DONE

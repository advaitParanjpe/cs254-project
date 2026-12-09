#!/bin/bash
# Area/timing runs (Yosys + OpenSTA, ASAP7 RVT TT) for the CMU and the
# Hopper-style tensor unit. Usage: area.sh <clock MHz> <dut>...
# Builds in $P8_SYN/<dut>_f<MHz>_<top>; logs in $P8_LOGS/area.
# ABC_COMB_DCH=1 in the environment is passed on to run_synth.sh (400 MHz closure).
set -u
source "$(dirname "$0")/env.sh"
MHZ=$1; shift
SYN=$P8_SYN/dut
OUT=$P8_LOGS/area
mkdir -p "$OUT"
unset VERILATOR_ROOT
fail=0
for dut in "$@"; do
  extra=()
  log=$OUT/${dut}_f${MHZ}.log
  start=$(date +%s)
  make -C "$SYN" "$dut" PREFIX=${dut}_f${MHZ} CLOCK_FREQ=$MHZ "${extra[@]}" > "$log" 2>&1
  rc=$?
  [ $rc -eq 0 ] || fail=1
  echo "$(date +%T) $dut @ ${MHZ} MHz: exit $rc after $(( $(date +%s) - start )) s" | tee -a "$OUT/runs.out"
done
exit $fail

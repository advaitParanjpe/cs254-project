#!/bin/bash
# The whole evaluation of cmu_design.md 8 at $P8_MHZ: synthesis, SimX
# baselines, the unit's equal-MAC sweep, port traces, gate-level power and
# the energy table. Four lanes run side by side:
#   synth   area.sh for the five targets (ABC_COMB_DCH=1 by default)
#   simx    Hopper-style baselines, then the unit's sweep and CMU trace at the
#           baseline's DXA read latency
#   volta   Volta-style baselines (about 6 h, the longest lane)
#   power   after synthesis: tensor-unit traces, every replay and idle run, energy.py
# Each stage leaves a marker in $P8_OUT/state and is skipped when the script
# is rerun; a failed stage leaves <stage>.failed and stops the stages after it.
# Logs: $P8_OUT/run_all/<stage>.log, progress in $P8_OUT/run_all/progress.txt.
# Run it in tmux, with memguard.sh alongside. collect.sh copies the results
# into the repository afterwards.
# Usage: [RUN_LANES="synth simx volta power"] run_all.sh   (RUN_LANES picks the lanes to run)
set -u
source "$(dirname "$0")/env.sh"
RATIO=${MEM_CLOCK_RATIO:-$(awk "BEGIN{print $P8_MHZ/1000}")}
export MEM_CLOCK_RATIO=$RATIO ABC_COMB_DCH=${ABC_COMB_DCH:-1}
ST=$P8_OUT/state; LG=$P8_OUT/run_all
mkdir -p "$ST" "$LG"
P=$EVAL/power; T=$P8_TRACES; Y=$P8_SYN; M=$P8_MHZ
HOPPER=$P8_LOGS/v30hbm/hopperq8_m$RATIO
export RATIO ST LG P T Y M HOPPER

say() { echo "$(date '+%F %T') $*" | tee -a "$LG/progress.txt"; }

stage() { # name command...: runs once; marker on success, <name>.failed on failure
  # Each stage runs in its own bash with -e and pipefail (functions exported
  # below), so a failed step inside it fails the stage.
  local n=$1 rc; shift
  [ -f "$ST/$n" ] && { say "skip   $n"; return 0; }
  rm -f "$ST/$n.failed"
  say "start  $n"
  bash -ec 'set -o pipefail; "$@"' "$n" "$@" > "$LG/$n.log" 2>&1; rc=$?
  if [ $rc -eq 0 ]; then
    touch "$ST/$n"; say "done   $n"
  else
    touch "$ST/$n.failed"; say "FAILED $n (exit $rc, log $LG/$n.log)"; return 1
  fi
}

need() { # stage...: wait for their markers; fail if one of them failed
  local n
  for n in "$@"; do
    until [ -f "$ST/$n" ]; do
      [ -f "$ST/$n.failed" ] && { say "stop: $n failed"; return 1; }
      sleep 30
    done
  done
}

all_passed() { # log dir: every run log there says PASSED
  local bad
  bad=$(grep -L PASSED "$1"/*_p*.log)
  [ -z "$bad" ] || { echo "not passed: $bad"; return 1; }
}

# --- stages ---
configure_unit() { mkdir -p "$P8_UNIT"; cd "$P8_UNIT"; "$P8_TREE/configure" --xlen=32 --tooldir="$TOOLDIR"; }
synth() { "$EVAL/area.sh" "$M" cmu_pe cmu cmu_cmd tcu_hopper tcu_hopper_bhf; }
baselines() { LOGSET=v30hbm "$EVAL/final_baselines.sh" "$1"; all_passed "$P8_LOGS/v30hbm/${1}q8_m$RATIO"; }
volta() { renice -n 5 -p $BASHPID > /dev/null; baselines volta; }
lats() { # the baseline's DXA read latency L per size: a 96-line transfer takes about 13 L + 12 cycles
  local n lat out=""
  for n in 256 512 1024; do
    lat=$(grep -ho "avg_gmem_lat=[0-9.]*" "$HOPPER/simx_sgemm_tcu_wg_tuned_-m$n-n$n-k${n}_p16.log" | head -1 | cut -d= -f2)
    out="$out $n:$(awk -v t="$lat" 'BEGIN{printf "%d", (t - 12) / 13 + 0.5}')"
    echo "$n: transfer $lat cycles"
  done
  echo "${out# }" | tee "$ST/base_lats.txt"
}
cmu_gemm_build() {
  local B=$P8_UNIT/hw/unittest/cmu_gemm
  mkdir -p "$B"; cp "$P8_TREE/hw/unittest/cmu_gemm/Makefile" "$B/"
  unset VERILATOR_ROOT; make -C "$B"
}
sweep() {
  BASE_LATS=$(cat "$ST/base_lats.txt") "$EVAL/cmu_gemm_sweep.sh" 3
  ! grep -L "^PASS" "$P8_LOGS"/cmu_gemm/gemm_*.log | grep .
}
cmu_trace() {
  local l256; l256=$(tr ' ' '\n' < "$ST/base_lats.txt" | grep '^256:' | cut -d: -f2)
  REBUILD=1 "$P/cmu_trace_run.sh" 256 "$l256"
  grep -q "^PASS" "$T/cmu_256/run.log"
}
tcu_trace() {
  "$P/tcu_trace_run.sh" "$1" 256
  grep -q PASSED "$P8_LOGS/v30pwr/hopper_pwr_${1}_m$RATIO/rtlsim_sgemm_tcu_wg_tuned_-m256-n256-k256_p0.log"
}
pe_power() {
  local B=$Y/cmu_pe_f${M}_VX_cmu_pe
  "$P/pe_power.sh" "$T/cmu_256/pe" c256 5
  [ "$(grep -c . "$B/pe_c256/results.txt")" = 256 ] && ! grep -q FAIL "$B/pe_c256/results.txt"
}
pe_idle() {
  local B=$Y/cmu_pe_f${M}_VX_cmu_pe
  python3 "$P/idle_trace.py" "$(ls "$T"/cmu_256/pe/*.trc | head -1)" "$T/idle_pe.trc" 20000 in_prop
  "$P/idle_power.sh" "$B/pe_replay" VX_cmu_pe "$B/out/VX_cmu_pe_mapped.v" \
    "$B/out/VX_cmu_pe.resolved.sdc" "$T/idle_pe.trc" "$B/pe_idle"
}
top_power() { "$P/top_power.sh" "$T/cmu_256/port.trc" c256; }
top_idle() {
  local B=$Y/cmu_f${M}_VX_cmu_boundary_top
  python3 "$P/idle_trace.py" "$T/cmu_256/port.trc" "$T/idle_top.trc" 20000
  "$P/idle_power.sh" "$B/top_replay" VX_cmu_boundary_top "$B/top_replay/net_sta.v" \
    "$B/out/VX_cmu_boundary_top.resolved.sdc" "$T/idle_top.trc" "$B/top_idle"
}
tcu_build() { case $1 in tfr) echo "tcu_hopper_f${M}_VX_tcu_unit_top" ;; bhf) echo "tcu_hopper_bhf_f${M}_VX_tcu_unit_top" ;; esac; }
tcu_power() {
  local b; b=$(tcu_build "$1")
  PAR=2 "$P/tcu_power.sh" "$b" "$T/${1}_256" "${1}256" 10
  [ "$(grep -c . "$Y/$b/tcu_${1}256/results.txt")" = 4 ]
}
tcu_idle() {
  local b; b=$Y/$(tcu_build "$1")
  python3 "$P/idle_trace.py" "$(ls "$T/${1}_256"/*cores\[0\]*.trc)" "$T/idle_tcu_$1.trc" 20000
  "$P/idle_power.sh" "$b/tcu_replay" VX_tcu_unit_top "$b/tcu_replay/net.v" \
    "$b/out/VX_tcu_unit_top.resolved.sdc" "$T/idle_tcu_$1.trc" "$b/tcu_idle"
}
energy() { python3 "$P/energy.py" "$P8_OUT/energy_256.csv" | tee "$P8_OUT/energy_256.txt"; ! grep -q pending "$P8_OUT/energy_256.txt"; }

export -f say all_passed configure_unit synth baselines volta lats cmu_gemm_build sweep cmu_trace \
  tcu_trace pe_power pe_idle top_power top_idle tcu_build tcu_power tcu_idle energy

# --- lanes ---
# Yosys and the full-GPU Verilator builds are the memory-heavy steps, so the
# tensor-unit traces wait for synthesis.
say "run_all: P8_MHZ=$M MEM_CLOCK_RATIO=$RATIO ABC_COMB_DCH=$ABC_COMB_DCH tree $P8_TREE out $P8_OUT"
stage configure_unit configure_unit || exit 1

LANES=" ${RUN_LANES:-synth simx volta power} "
lane() { [[ $LANES == *" $1 "* ]]; }
lane synth && ( stage synth synth ) &
lane simx && ( stage simx_hopper baselines hopper && stage lats lats && stage cmu_gemm_build cmu_gemm_build \
  && stage sweep sweep && stage cmu_trace cmu_trace ) &
lane volta && ( stage simx_volta volta ) &
lane power && ( need synth && stage trace_tfr tcu_trace tfr && stage trace_bhf tcu_trace bhf \
  && need cmu_trace \
  && stage pe_power pe_power && stage pe_idle pe_idle \
  && stage top_power top_power && stage top_idle top_idle \
  && stage tcu_tfr tcu_power tfr && stage tcu_tfr_idle tcu_idle tfr \
  && stage tcu_bhf tcu_power bhf && stage tcu_bhf_idle tcu_idle bhf \
  && stage energy energy ) &
wait
say "run_all: finished; $(ls "$ST" | grep -c failed) failed stage(s)"

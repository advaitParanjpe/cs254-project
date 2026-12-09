#!/bin/bash
# Gate-level power of the baseline tensor unit, one core at a time
# (cmu_design.md 8.7): each core's port trace from tcu_trace_run.sh
# (tcu_tracer.sv) is replayed into the mapped VX_tcu_unit_top of a synthesis
# build in $P8_SYN (e.g. tcu_hopper_f400_VX_tcu_unit_top) with outputs checked, and OpenSTA reports that core's power.
# The replay binary is built once in <build>/tcu_replay and reused (rm -r it
# after a netlist change), from the netlist with short net names
# (shorten_ids.py), which OpenSTA then reads too.
# Usage: [BUILD_ONLY=1] [PAR=n] tcu_power.sh <synthesis build name> <trace dir> <tag> [skip]
# Results: <build>/tcu_<tag>/<core>/power.rpt and tcu_<tag>/summary.csv
set -eu
source "$(dirname "$0")/../env.sh"
VH=$P8_TREE
SYN=$P8_SYN
LIBS=$P8_UNIT/hw/syn/libs/asap7
B=$SYN/$1; TOP=VX_tcu_unit_top
TR=$(realpath "$2"); TAG=$3; SKIP=${4:-4}
HERE=$(cd "$(dirname "$0")" && pwd)
[ -f "$LIBS/verilog/asap7_rvt_cells_sim.v" ] || python3 "$HERE/sim_cells.py" "$LIBS/verilog/asap7_rvt_cells.v" "$LIBS/verilog/asap7_rvt_cells_sim.v"
NET=$B/out/${TOP}_mapped.v; SDC=$B/out/${TOP}.resolved.sdc
W=$B/tcu_$TAG; rm -rf "$W"; mkdir -p "$W"
R=$B/tcu_replay
t0=$(date +%s)
if [ ! -x "$R/obj/Vtb" ]; then
  rm -rf "$R"; mkdir -p "$R"
  python3 "$HERE/shorten_ids.py" "$NET" "$R/net.v" "$R/net_ids.txt"
  first=$(ls "$TR"/*tcu_unit*.trc | head -1)
  python3 "$HERE/gen_tb.py" "$B" $TOP "$first" "$R/tb" "$SKIP"
  unset VERILATOR_ROOT
  "$TOOLDIR/verilator/bin/verilator" --binary --timing --trace-saif \
    --trace-underscore --trace-depth 99 -Wno-fatal -Wno-SPECIFYIGN -Wno-lint -Wno-style \
    --top-module tb --Mdir "$R/obj" -j 6 \
    "$LIBS/verilog/asap7_rvt_cells_sim.v" "$R/net.v" -f "$R/tb/tb.f" > "$R/build.log" 2>&1
fi
echo "== $1 $TAG: replay build $(( $(date +%s) - t0 )) s"
[ -n "${BUILD_ONLY:-}" ] && exit 0   # BUILD_ONLY=1: stop after the replay build
# One core: replay, SAIF, STA. PAR=n replays n cores at a time (default 1).
run_core() {
  local t=$1
  c=$(basename "$t" .trc | grep -o 'g_cores\[[0-9]*\]\|core[0-9]*\|cores\[[0-9]*\]' | head -1 | tr -d '[]'); c=${c:-$(basename "$t" .trc)}
  d=$W/$c; mkdir -p "$d"
  t1=$(date +%s)
  (cd "$d" && "$R/obj/Vtb" +trace="$t" > sim.log 2>&1)
  if ! grep -q "TB PASS" "$d/sim.log"; then echo "$c FAIL: $(grep 'TB ' "$d/sim.log" | tail -1)"; return; fi
  python3 "$VH/hw/scripts/saif_filter.py" --instance dut --top $TOP --rename-root \
    -o "$d/gate.saif" "$d/gate_raw.saif" > "$d/filter.log" 2>&1
  rm -f "$d/gate_raw.saif"
  (cd "$d" && TOP=$TOP NETLIST=$R/net.v LIB_TGT=$LIBS/lib/asap7_rvt_tt.lib LIB_ROOT= \
    SDC_FILE=$SDC RPT_DIR=$d SAIF_FILE=$d/gate.saif SAIF_INST=$TOP \
    "$TOOLDIR/sta/bin/sta" "$VH/hw/syn/yosys/run_sta.tcl" > sta.log 2>&1)
  rm -f "$d/gate.saif"
  n=$(grep -o 'TB PASS: [0-9]*' "$d/sim.log" | awk '{print $3}')
  echo "$c $(awk '/^Total/{print $2, $3, $4, $5}' "$d/power.rpt") $n" | tee -a "$W/results.txt"
  echo "   $c: $(( $(date +%s) - t1 )) s, pins $(head -2 "$d/saif_annotated.rpt" | tr -s ' \n' ' ')"
}
n=0
for t in $(ls "$TR"/*tcu_unit*.trc); do
  run_core "$t" & n=$((n + 1))
  if [ $n -ge "${PAR:-1}" ]; then wait -n || true; n=$((n - 1)); fi
done
wait
{ echo "core,internal_W,switching_W,leakage_W,total_W,cycles"; sort -V "$W/results.txt" | tr ' ' ','; } > "$W/summary.csv"
cat "$W/summary.csv"

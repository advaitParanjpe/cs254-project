#!/bin/bash
# Gate-level power of every CMU cell (cmu_design.md 8.7): each cell's port
# trace (cmu_pe_tracer.sv) is replayed into the mapped cell of the $P8_MHZ MHz
# cmu_pe build with outputs checked, and OpenSTA reports that cell's power.
# The replay binary is built once in <cmu_pe build>/pe_replay and reused for
# every trace set (rm -r it after a netlist change); runs go JOBS at a time.
# Usage: pe_power.sh <trace dir> <tag> [JOBS]
# Results: <cmu_pe build>/pe_<tag>/<cell>/power.rpt and pe_<tag>/summary.csv
set -eu
source "$(dirname "$0")/../env.sh"
VH=$P8_TREE
SYN=$P8_SYN
LIBS=$P8_UNIT/hw/syn/libs/asap7
B=$SYN/cmu_pe_f${P8_MHZ}_VX_cmu_pe; TOP=VX_cmu_pe
TR=$(realpath "$1"); TAG=$2; JOBS=${3:-5}
HERE=$(cd "$(dirname "$0")" && pwd)
# edge-triggered flop models for Verilator (sim_cells.py)
[ -f "$LIBS/verilog/asap7_rvt_cells_sim.v" ] || python3 "$HERE/sim_cells.py" "$LIBS/verilog/asap7_rvt_cells.v" "$LIBS/verilog/asap7_rvt_cells_sim.v"
W=$B/pe_$TAG; rm -rf "$W"; mkdir -p "$W"
R=$B/pe_replay
if [ ! -x "$R/obj/Vtb" ]; then
  rm -rf "$R"; mkdir -p "$R"
  first=$(ls "$TR"/*.trc | head -1)
  python3 "$HERE/gen_tb.py" "$B" $TOP "$first" "$R/tb" 4 in_prop
  unset VERILATOR_ROOT
  "$TOOLDIR/verilator/bin/verilator" --binary --timing --trace-saif \
    --trace-underscore --trace-depth 99 -Wno-fatal -Wno-SPECIFYIGN \
    --top-module tb --Mdir "$R/obj" -j 6 \
    "$LIBS/verilog/asap7_rvt_cells_sim.v" "$B/out/${TOP}_mapped.v" -f "$R/tb/tb.f" > "$R/build.log" 2>&1
fi
export W R B TOP VH LIBS
one() {
  t=$1; c=$(basename "$t" .trc); c=${c#TOP.VX_cmu_boundary_top.datapath.array.}; c=${c%.pe.tr}
  d=$W/$c; mkdir -p "$d"; cd "$d"
  "$R/obj/Vtb" +trace="$t" > sim.log 2>&1
  grep -q "TB PASS" sim.log || { echo "$c FAIL"; return 0; }
  python3 "$VH/hw/scripts/saif_filter.py" --instance dut --top $TOP --rename-root -o gate.saif gate_raw.saif > /dev/null 2>&1
  rm -f gate_raw.saif
  TOP=$TOP NETLIST=$B/out/${TOP}_mapped.v LIB_TGT=$LIBS/lib/asap7_rvt_tt.lib LIB_ROOT= \
    SDC_FILE=$B/out/${TOP}.resolved.sdc RPT_DIR=$d SAIF_FILE=$d/gate.saif SAIF_INST=$TOP \
    "$TOOLDIR/sta/bin/sta" "$VH/hw/syn/yosys/run_sta.tcl" > sta.log 2>&1
  rm -f gate.saif
  echo "$c $(awk '/^Total/{print $2, $3, $4, $5}' power.rpt) $(grep -o 'TB PASS: [0-9]*' sim.log | awk '{print $3}')"
}
export -f one
ls "$TR"/*.trc | xargs -P "$JOBS" -I{} bash -c 'one "$@"' _ {} > "$W/results.txt"
{ echo "cell,internal_W,switching_W,leakage_W,total_W,cycles"; sort -V "$W/results.txt" | tr ' ' ','; } > "$W/summary.csv"
echo "$(grep -c . "$W/results.txt") cells, $(grep -c FAIL "$W/results.txt" || true) failed"
awk -F, 'NR>1 && $5 != "" {s+=$5; n++} END {printf "sum %.4e W over %d cells, mean %.4e W\n", s, n, s/n}' "$W/summary.csv"

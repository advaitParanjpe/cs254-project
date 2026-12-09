#!/bin/bash
# Gate-level power of the CMU's logic outside its 256 cells (cmu_design.md 8.7):
# ingress, sequencer, datapath control, the 16 fp32 adders, C writer.
# Simulation: the $P8_MHZ MHz cmu build's mapped netlist with VX_cmu_pe taken from
# RTL (each cell is a keep_hierarchy instance; pe_power.sh covers them at gate
# level), driven by cmu_gemm's port trace (-t) with outputs checked.
# STA: the same netlist with VX_cmu_pe reduced to an empty shell, so the report
# holds only the logic outside the cells. SRAMs are blackboxes (CACTI).
# The replay binary is built once in <cmu build>/top_replay and reused for every
# trace (rm -r it after a netlist change).
# Usage: top_power.sh <port trace> <tag>
set -eu
source "$(dirname "$0")/../env.sh"
VH=$P8_TREE
SYN=$P8_SYN
LIBS=$P8_UNIT/hw/syn/libs/asap7
B=$SYN/cmu_f${P8_MHZ}_VX_cmu_boundary_top; TOP=VX_cmu_boundary_top
TR=$(realpath "$1"); TAG=$2
HERE=$(cd "$(dirname "$0")" && pwd)
# edge-triggered flop models for Verilator (sim_cells.py)
[ -f "$LIBS/verilog/asap7_rvt_cells_sim.v" ] || python3 "$HERE/sim_cells.py" "$LIBS/verilog/asap7_rvt_cells.v" "$LIBS/verilog/asap7_rvt_cells_sim.v"
W=$B/top_$TAG; rm -rf "$W"; mkdir -p "$W"
R=$B/top_replay
NET=$B/out/${TOP}_mapped.v
t0=$(date +%s)
if [ ! -x "$R/obj/Vtb" ]; then
  rm -rf "$R"; mkdir -p "$R"
  start=$(grep -n "^module VX_cmu_pe(" "$NET" | cut -d: -f1)
  # netlist without the cell module (simulation) and with an empty cell (STA)
  head -n $((start - 1)) "$NET" > "$R/net_sim.v"
  { cat "$R/net_sim.v"
    awk -v s="$start" 'NR >= s && /^module|^ *(input|output)/ {print} NR >= s && /^endmodule/ {print; exit}' "$NET"
  } > "$R/net_sta.v"
  python3 "$HERE/gen_tb.py" "$B" $TOP "$TR" "$R/tb" 4
  HF=$VH/third_party/hardfloat/source
  { echo "+incdir+$P8_UNIT/hw+$VH/hw/rtl+$VH/hw/rtl/libs+$VH/hw/rtl/cmu+$HF+$HF/RISCV"
    echo "+define+SIMULATION"
    for f in bsg_hardfloat_pkg.sv HardFloat_primitives.v HardFloat_rawFN.v fNToRecFN.v recFNToFN.v \
             recFNToRecFN.v mulAddRecFN.v addRecFN.v; do echo "$HF/$f"; done
    echo "$VH/hw/rtl/tcu/bhf/bsg_counting_leading_zeros.sv"
    echo "$VH/hw/rtl/cmu/VX_cmu_fma.sv"
    echo "$VH/hw/rtl/cmu/VX_cmu_pe.sv"
    cat "$R/tb/tb.f"
  } > "$R/tb_top.f"
  unset VERILATOR_ROOT
  "$TOOLDIR/verilator/bin/verilator" --binary --timing --trace-saif \
    --trace-underscore --trace-depth 99 -Wno-fatal -Wno-SPECIFYIGN -Wno-lint -Wno-style \
    --top-module tb --Mdir "$R/obj" -j 6 \
    "$LIBS/verilog/asap7_rvt_cells_sim.v" "$R/net_sim.v" -f "$R/tb_top.f" > "$R/build.log" 2>&1
fi
t1=$(date +%s)
(cd "$W" && "$R/obj/Vtb" +trace="$TR" > sim.log 2>&1)
t2=$(date +%s)
grep -q "TB PASS" "$W/sim.log" || { echo "replay failed: $W/sim.log" >&2; grep "TB " "$W/sim.log" | tail -5 >&2; exit 1; }
python3 "$VH/hw/scripts/saif_filter.py" --instance dut --top $TOP --rename-root \
  -o "$W/gate.saif" "$W/gate_raw.saif" > "$W/filter.log" 2>&1
rm -f "$W/gate_raw.saif"
(cd "$W" && TOP=$TOP NETLIST=$R/net_sta.v LIB_TGT=$LIBS/lib/asap7_rvt_tt.lib LIB_ROOT= \
  SDC_FILE=$B/out/${TOP}.resolved.sdc RPT_DIR=$W SAIF_FILE=$W/gate.saif SAIF_INST=$TOP \
  "$TOOLDIR/sta/bin/sta" "$VH/hw/syn/yosys/run_sta.tcl" > sta.log 2>&1)
t3=$(date +%s)
echo "== top $TAG: build $((t1 - t0)) s, sim $((t2 - t1)) s, sta $((t3 - t2)) s"
grep "TB " "$W/sim.log" | tail -2
grep -E "^Total|^Sequential|^Combinational" "$W/power.rpt"
echo "pins: $(head -2 "$W/saif_annotated.rpt" | tr -s ' \n' ' ')"

#!/bin/bash
# Idle power of a replayed unit (cmu_design.md 8.7): runs an existing replay
# binary (from power.sh, pe_power.sh or top_power.sh) on an idle trace from
# idle_trace.py, then SAIF and STA as those scripts do. Outputs are not checked.
# Usage: idle_power.sh <replay dir with obj/Vtb> <top> <STA netlist> <SDC> <idle trace> <out dir>
set -eu
source "$(dirname "$0")/../env.sh"
VH=$P8_TREE
LIBS=$P8_UNIT/hw/syn/libs/asap7
R=$(realpath "$1"); TOP=$2; NET=$(realpath "$3"); SDC=$(realpath "$4"); TR=$(realpath "$5"); W=$6
rm -rf "$W"; mkdir -p "$W"; W=$(realpath "$W")
(cd "$W" && "$R/obj/Vtb" +trace="$TR" > sim.log 2>&1)
python3 "$VH/hw/scripts/saif_filter.py" --instance dut --top "$TOP" --rename-root \
  -o "$W/gate.saif" "$W/gate_raw.saif" > "$W/filter.log" 2>&1
rm -f "$W/gate_raw.saif"
(cd "$W" && TOP=$TOP NETLIST=$NET LIB_TGT=$LIBS/lib/asap7_rvt_tt.lib LIB_ROOT= \
  SDC_FILE=$SDC RPT_DIR=$W SAIF_FILE=$W/gate.saif SAIF_INST=$TOP \
  "$TOOLDIR/sta/bin/sta" "$VH/hw/syn/yosys/run_sta.tcl" > sta.log 2>&1)
echo "== idle $TOP ($(grep -c . "$TR") trace lines)"
grep -E "^Total" "$W/power.rpt"
echo "pins: $(head -2 "$W/saif_annotated.rpt" | tr -s ' \n' ' ')"

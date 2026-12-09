#!/bin/bash
# RTL simulation of one whole GEMM through the CMU (hw/unittest/cmu_gemm with
# the DXA model of cmu_design.md 8.5), with cmu_pe_tracer.sv bound into every
# cell, for gate-level power (cmu_design.md 8.7). Writes $P8_TRACES/cmu_<size>/:
#   port.trc  the unit's ports, for top_power.sh
#   pe/       one trace per cell, for pe_power.sh
#   run.log   the run's cycles, read by energy.py
# The traced binary is built once in $P8_UNIT/hw/unittest/cmu_gemm_pwr
# and rebuilt by make when its sources or the config change; REBUILD=1 cleans first.
# Usage: cmu_trace_run.sh [size, default 256] [DXA read latency, default 24]
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
source "$HERE/../env.sh"
N=${1:-256}; LAT=${2:-24}
B=$P8_UNIT/hw/unittest/cmu_gemm_pwr
mkdir -p "$B"
cp "$P8_TREE/hw/unittest/cmu_gemm/Makefile" "$B/"
unset VERILATOR_ROOT
[ -n "${REBUILD:-}" ] && make -C "$B" clean > /dev/null
make -C "$B" PARAMS="$HERE/cmu_pe_tracer.sv" > "$B/build.log" 2>&1
D=$P8_TRACES/cmu_$N; rm -rf "$D"; mkdir -p "$D/pe"
rc=0
/usr/bin/time -v "$B/cmu_gemm" -m "$N" -n "$N" -k "$N" -l "$LAT" -t "$D/port.trc" \
  +pe_trace_dir="$D/pe" > "$D/run.log" 2>&1 || rc=$?
echo "EXIT $rc" >> "$D/run.log"
head -2 "$D/run.log"; du -sh "$D"
exit $rc

#!/bin/bash
# Copy the compact results of the evaluation runs into the repository
# (default docs/results/cmu_gemm_eval): run logs, synthesis summaries and
# reports, gate-level power summaries and reports, the CMU trace run's log,
# and energy.py's table. Leaves out netlists, SAIF, traces and yosys.log.
# The copy has the layout energy.py expects, so
#   P8_SYN=<dest>/syn P8_LOGS=<dest>/logs P8_TRACES=<dest>/traces energy.py
# runs from it alone.
# Usage: collect.sh [MHz...]   (default $P8_MHZ; e.g. collect.sh 375 800)
set -eu
source "$(dirname "$0")/env.sh"
DEST=${DEST:-$P8_TREE/docs/results/cmu_gemm_eval}
MHZS=${*:-$P8_MHZ}
mkdir -p "$DEST/logs" "$DEST/syn" "$DEST/traces"
SMALL="synth_summary.csv summary.csv results.txt power.rpt setup.rpt hold.rpt wns.rpt tns.rpt \
worst_slack.rpt stat_lib.rpt sram_area.rpt sim.log sta.log filter.log"
copy_small() { # src dir, dest dir
  local f; mkdir -p "$2"
  for f in $SMALL; do [ -f "$1/$f" ] && cp "$1/$f" "$2/"; done; return 0
}
for set in v30hbm v30final v30pwr cmu_gemm area; do
  [ -d "$P8_LOGS/$set" ] && rsync -a --exclude '*.trc' "$P8_LOGS/$set/" "$DEST/logs/$set/"
done
for m in $MHZS; do
  for b in "$P8_SYN"/{cmu_cmd,cmu,cmu_pe,tcu_hopper,tcu_hopper_bhf}_f${m}_*; do
    [ -d "$b" ] || continue
    d=$DEST/syn/$(basename "$b")
    copy_small "$b" "$d"; copy_small "$b/reports" "$d/reports"
    for r in "$b"/{pe,top,tcu,power}_*; do
      [ -d "$r" ] || continue
      case $r in *_replay) continue ;; esac
      copy_small "$r" "$d/$(basename "$r")"
      # per-core runs (tensor units); the 256 per-cell runs stay in summary.csv
      subs=("$r"/*/)
      if [ -d "${subs[0]}" ] && [ ${#subs[@]} -le 8 ]; then
        for s in "${subs[@]}"; do copy_small "$s" "$d/$(basename "$r")/$(basename "$s")"; done
      fi
    done
  done
done
for t in "$P8_TRACES"/cmu_*/run.log; do
  [ -f "$t" ] && { mkdir -p "$DEST/traces/$(basename "$(dirname "$t")")"; cp "$t" "$DEST/traces/$(basename "$(dirname "$t")")/"; }
done
du -sh "$DEST"

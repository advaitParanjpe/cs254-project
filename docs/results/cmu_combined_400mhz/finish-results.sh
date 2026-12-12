#!/usr/bin/env bash
set -euo pipefail
cd /home/advaitparanjpe/Desktop/cs254-project/cmu-combined-physical
result=results/cmu_combined_400mhz
python3 - <<'PY'
from pathlib import Path
import json,shutil
root=Path('results/cmu_combined_400mhz')
assert json.loads((root/'power-optimized/results.json').read_text())['complete']
assert json.loads((root/'validation/combined-audit.json').read_text())['complete']
for source,dest in [('build_activity_combined/activity-final','activity-optimized'),('build_simx_combined/simx-final','simx-optimized'),('build_synth_final/physical','synthesis-optimized'),('docs/results/cmu_physical','baseline-published')]:
 shutil.copytree(source,root/dest)
PY
python3 ci/cmu_power_report.py --cmu-analysis "$result/power-optimized" --wgmma-analysis "$result/baseline/power/wgmma" --cmu-activity "$result/activity-optimized" --wgmma-activity "$result/baseline/activity/wgmma" --memory "$result/baseline/memory" --output "$result"
python3 ci/cmu_physical_report.py --synthesis "$result/synthesis-optimized" --tcu-synthesis "$result/baseline/synthesis/tcu" --cmu-activity "$result/activity-optimized" --wgmma-activity "$result/baseline/activity/wgmma" --simx-results docs/results/cmu_decode_scaling/results.csv --cmu-simx-results "$result/simx-optimized/results.csv" --output "$result" --no-plot
python3 ci/cmu_combined_report.py --baseline "$result/baseline-published" --optimized "$result" --output "$result"
python3 ci/cmu_physical_archive.py --cmu-synthesis build_synth_final/physical --tcu-synthesis "$result/baseline/synthesis/tcu" --cmu-prepared "$result/prepared-final" --tcu-prepared "$result/baseline/prepared/tcu" --cmu-analysis "$result/power-optimized" --wgmma-analysis "$result/baseline/power/wgmma" --cmu-activity "$result/activity-optimized" --wgmma-activity "$result/baseline/activity/wgmma" --memory "$result/baseline/memory" --opensta-source /home/advaitparanjpe/Desktop/cs254-project/vortex/build_physical/OpenSTA --liberty build_synth_final/hw/syn/libs/asap7/lib/asap7_rvt_tt.lib --validation "$result/validation" --output "$result"
python3 ci/cmu_physical_verify.py "$result" > "$result/validation/final-evidence-verify.log" 2>&1

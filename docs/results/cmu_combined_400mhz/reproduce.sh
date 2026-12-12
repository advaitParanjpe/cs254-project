#!/usr/bin/env bash
set -euo pipefail
# Run from the isolated source checkout. All output paths must be new.
# Source base: 02788f36fd44e7cf264c81ececef307adbc1bd2c plus source.diff / source-snapshot.
: "${RUNTIME_TOOLS:?parent containing the pinned v3.0.1 runtime toolchain}"
: "${EDA_TOOLS:?parent containing pinned yosys, sv2v and sta installations}"
: "${POWER_STA:?OpenSTA 3.2 executable at commit 97072f9b0b7064b3a764f150d4242859e5322930}"
: "${OPENSTA_SOURCE:?OpenSTA source directory at the same commit}"
: "${CACTI_SOURCE:?CACTI source/build at commit 1ffd8dfb10303d306ecd8d215320aea07651e878}"
study_root=$(pwd)
study_output=${STUDY_OUTPUT:-$study_root/results/cmu_combined_reproduction}
mkdir "$study_output"
git submodule update --init --recursive
make -C third_party softfloat ramulator -j2
python3 ci/cmu_physical_verify.py docs/results/cmu_physical --sta "$POWER_STA" > "$study_output/baseline-verify.log" 2>&1
for directory in build_repro_synthesis build_repro_activity build_repro_simx; do
    mkdir "$directory"
    (cd "$directory" && ../configure --xlen=32 --tooldir="$RUNTIME_TOOLS")
done
(cd build_repro_synthesis && python3 ../ci/cmu_physical_synth.py --tools="$EDA_TOOLS" --targets=cmu_core --cmu-variant=combined --output=physical)
(cd build_repro_activity && make -C sw/kernel && THREADS=4 python3 ../ci/cmu_power_activity.py --backend=cmu --cores=4 --cmu-variant=combined --clock-mhz=400 --output=activity)
(cd build_repro_simx && make -C sw/kernel && THREADS=4 python3 ci/cmu_optimization_compare.py --variant=combined --drivers=simx --output=simx)
python3 ci/cmu_power_memory.py --cacti="$CACTI_SOURCE" --output="$study_output/memory"
python3 ci/cmu_power_prepare.py \
    --pre-json build_repro_synthesis/hw/syn/yosys/physical_cmu_core_VX_cmu_core_top/out/VX_cmu_core_top.json \
    --mapped-json build_repro_synthesis/hw/syn/yosys/physical_cmu_core_VX_cmu_core_top/out/VX_cmu_core_top_mapped.json \
    --yosys "$EDA_TOOLS/yosys/bin/yosys" --output "$study_output/prepared"
python3 ci/cmu_power_analyze.py --activity build_repro_activity/activity --prepared "$study_output/prepared" \
    --sdc build_repro_synthesis/physical/cmu_core/clock.sdc \
    --liberty build_repro_synthesis/hw/syn/libs/asap7/lib/asap7_rvt_tt.lib \
    --sta "$POWER_STA" --output "$study_output/power"
python3 ci/cmu_combined_audit.py --synthesis-build build_repro_synthesis --activity build_repro_activity/activity \
    --simx build_repro_simx/simx --prepared "$study_output/prepared" --output "$study_output/validation"
# Extract the already verified baseline archive for aggregation; it contains only regular relative files.
mkdir "$study_output/baseline"
tar -xzf docs/results/cmu_physical/evidence.tar.gz -C "$study_output/baseline"
python3 ci/cmu_power_report.py --cmu-analysis "$study_output/power" \
    --wgmma-analysis "$study_output/baseline/power/wgmma" --cmu-activity build_repro_activity/activity \
    --wgmma-activity "$study_output/baseline/activity/wgmma" --memory "$study_output/memory" --output "$study_output"
python3 ci/cmu_physical_report.py --synthesis build_repro_synthesis/physical \
    --tcu-synthesis "$study_output/baseline/synthesis/tcu" --cmu-activity build_repro_activity/activity \
    --wgmma-activity "$study_output/baseline/activity/wgmma" --simx-results docs/results/cmu_decode_scaling/results.csv \
    --cmu-simx-results build_repro_simx/simx/results.csv --output "$study_output" --no-plot
python3 ci/cmu_combined_report.py --baseline docs/results/cmu_physical --optimized "$study_output" --output "$study_output"
# If synthesis fails setup, the script deliberately stops with raw signed slack preserved.
# Diagnostic-only power may be obtained with --allow-timing-failure; never relabel it as timing-validated.

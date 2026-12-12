# Reproduce the optimized CMU physical study

This branch contains the complete optimized physical-study source and archived evidence used in the CS254A final report. No separately supplied ZIP, Git LFS, or private download is required. The original source revision `02788f36fd44e7cf264c81ececef307adbc1bd2c`, its archived patch, and all supplemental source files have already been applied to this checkout.

The submitted PDF names this payload `CS254A_CMU_physical.zip` and prints `python3 cmu_combined_400mhz/verify_results.py`. The repository publishes the same source and evidence directly. That printed command is supported from this checkout without ZIP extraction. The simulation and original-physical commit pins in the PDF are unchanged.

## Verify the reported results without EDA tools

Use Python 3.11 or newer:

```sh
git clone --branch artifacts/cmu-combined-400mhz https://github.com/advaitParanjpe/cs254-project.git
cd cs254-project
python3 cmu_combined_400mhz/verify_results.py --eda-evidence
```

Omit `--eda-evidence` to run exactly the verification command printed in the submitted PDF. The entry point delegates to `ci/cmu_combined_verify.py`, forwarding its options and exit status.

The command restores seven individually gzip-compressed evidence files, checks their original SHA-256 values, verifies the checkout against the archived source hashes, and runs the unchanged study verifier. It checks 3,162 archived files, the 33-row three-design logic/power/memory accounting, all ten combined timing comparisons, and the independent power cross-check. With `--eda-evidence`, it also verifies the 476-file compact evidence archive and regenerates its 22-row optimized/WGMMA energy table. This is verification of recorded measurements, not a new simulation or synthesis run.

The restored files are ignored by Git. All compressed inputs are ordinary files in this repository; compression keeps individual files below GitHub's size limit. Allow several gigabytes of free disk space for the checkout and verification.

## Rerun simulation and physical implementation

The repository root already contains the exact measured source, so there is no need to fetch a bundle, apply a patch, or overlay the source snapshot. Initialize the pinned submodules:

```sh
git submodule update --init --recursive
```

Install the Linux build dependencies in [the setup guide](../install_vortex.md). The runtime toolchain is pinned to Vortex v3.0.1. Physical replay additionally needs the recorded Yosys, sv2v, OpenSTA, and CACTI versions. Set these paths to your installed tools:

```sh
export RUNTIME_TOOLS=/absolute/path/to/tools-v3.0.1
export EDA_TOOLS=/absolute/path/to/eda-tools
export POWER_STA=/absolute/path/to/OpenSTA/sta
export OPENSTA_SOURCE=/absolute/path/to/OpenSTA
export CACTI_SOURCE=/absolute/path/to/cacti
mkdir -p results
bash docs/results/cmu_combined_400mhz/reproduce.sh
```

`POWER_STA` and `OPENSTA_SOURCE` must use OpenSTA commit `97072f9b0b7064b3a764f150d4242859e5322930`; CACTI must use `1ffd8dfb10303d306ecd8d215320aea07651e878`. CMake must be on `PATH`. Create the parent `results/` directory as shown above; it is absent from a fresh clone. If you set `STUDY_OUTPUT` to a custom path, create its parent directory instead. The script requires fresh `build_repro_*` directories and a fresh output directory (`results/cmu_combined_reproduction` by default). Exact tool hashes, dependencies, constraints, and commands are retained in [commands.txt](cmu_combined_400mhz/commands.txt), [validation](cmu_combined_400mhz/validation/), and the synthesis/power manifests. The [archived README](cmu_combined_400mhz/README.txt) preserves the original study's provenance and scope; its bundle/patch bootstrap is unnecessary on this branch.

Primary report tables are [area/timing](cmu_combined_400mhz/comparison_area_timing.csv), [ten-shape results](cmu_combined_400mhz/presentation_values.csv), and [power/energy](cmu_combined_400mhz/comparison_power_energy.csv). The [scope and known issues](cmu_combined_400mhz/scope-and-issues.txt) remain applicable: these are pre-layout component estimates, not whole-chip or silicon measurements.

The independent [optimization study](../proposals/cmu_optimizations.md) and [WGMMA comparison](../proposals/cmu_decode_scaling.md#reproduce-and-audit) remain pinned to `9f77f22dd1c1d80038923b88301eba001a803fc3` in the report. Their recorded result is 100 numerical passes and 49/50 timing pairs; the epilogue-only M1/K64 discrepancy is disclosed.

Validation status: the public checkout has passed source/evidence verification and archived table regeneration. The full tool installation, simulation, synthesis, and power-analysis sequence above has not been rerun end to end from a fresh checkout during repository publication.

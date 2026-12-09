# Large-GEMM evaluation results (cmu_design.md §8)

Compact results of the scripts in
[ci/cmu_gemm_eval](../../../ci/cmu_gemm_eval/), copied by its `collect.sh`.
Measured at a 375 MHz core (`MEM_CLOCK_RATIO=0.375`) before the switch to
400 MHz (cmu_design.md §4).

- `logs/v30hbm`: final baselines against 1 GHz HBM2 (§8);
  `logs/v30final`: the same with SimX's default memory timing.
- `logs/cmu_gemm`: the unit's equal-MAC sweep (§8.5).
- `logs/area`: synthesis runs (§8.6), with the superseded wrapper
  (`old_wrapper`, `wrap1`), pre-`keep_hierarchy` (`pre_keephier`) and
  lane-mask (`lane_mask_pruned`) runs.
- `logs/v30pwr`: full-GPU RTL runs that wrote the tensor-unit traces (§8.7).
- `syn/<target>_f<MHz>_<top>/`: synthesis summary and reports (area, timing,
  SRAM estimate), and the gate-level power runs: `pe_c256` (256 cells),
  `top_c256` (rest of the unit), `tcu_tfr256` and `tcu_bhf256` (four tensor
  units each), and the `*_idle` runs.
- `traces/cmu_256/run.log`: the CMU trace run (cycles and result).
- `energy_256.csv`, `energy_256.txt`: the energy table of §8.7.

Left out: netlists, SAIF, traces and `yosys.log`. `energy.py` reproduces
`energy_256.csv` from these files alone; see the README in `ci/cmu_gemm_eval`.

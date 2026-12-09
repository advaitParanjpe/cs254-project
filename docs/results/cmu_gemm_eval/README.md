# Large-GEMM evaluation results (cmu_design.md §8)

Compact results of the scripts in
[ci/cmu_gemm_eval](../../../ci/cmu_gemm_eval/), copied by its `collect.sh`.
Measured at the comparison's 400 MHz core against 1 GHz HBM2
(`MEM_CLOCK_RATIO=0.4`, cmu_design.md §4), with `ABC_COMB_DCH=1` synthesis.
The earlier 375 MHz set (`MEM_CLOCK_RATIO=0.375`, no `&dch`, before the merge
of Person B's branch) is kept under the `m0.375` and `f375` names and in
`energy_256_f375.*`.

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
the 400 MHz `energy_256.csv` from these files alone; see the README in
`ci/cmu_gemm_eval`. (`traces/cmu_256/run.log` is the 400 MHz CMU run, so the
375 MHz table no longer reproduces from this directory.)

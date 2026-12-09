# Person A / Claude handoff — updated 2026-12-08

This is the Person B handoff on `person-b/cmu-command`, intended for Louis
(Person A) and Claude. Read the repository's [AGENTS.md](../../AGENTS.md) and
[PROJECT.md](../../PROJECT.md) first. The project is in final evaluation and
report preparation: the integrated accelerator and performance study exist;
physical-cost evaluation is now complete, with report/presentation contributions
ready for integration into the joint deliverables.

## Get the current work

Fetch `origin` and integrate `origin/person-b/cmu-command` into your working
branch using the team's normal merge/review workflow. Preserve any local
Person A work. The Person B push includes the earlier fused-MLP/multicore
commit `a1cd4075a` and the decode/scaling implementation, results and this note.
Do not assume `main` already contains this handoff.

## What is already implemented

- **Person A:** PE cells, 16×16 systolic array, 64-KiB operand SRAM, 32-KiB
  accumulator SRAM, block executor, C writer, and tuned WGMMA baseline.
  Component RTL/C++ parity and whole-GEMM unit measurements are documented in
  [cmu_design.md](cmu_design.md).
- **Person B:** ABI-2 command FIFO/MMIO, sequencer, protected DXA operand
  ingress, socket integration, matching SimX models, STORE/FENCE visibility,
  GEMM/GEMV/skinny tests and multicore ownership/consumer-cache tests. See
  [cmu_socket.md](cmu_socket.md).
- **Workloads and evaluation:** matched single-launch CMU/WMMA/WGMMA fused
  MLP kernels, shared FP16 activation conversion, comparison/audit tools,
  and the completed ten-shape, two/four-core CMU-versus-WGMMA study. Read
  [cmu_fused.md](cmu_fused.md) and then
  [cmu_decode_scaling.md](cmu_decode_scaling.md).
- **Timing corrections:** SimX socket delay, issue arbitration, request
  arbitration under backpressure, TCU input readiness and per-bank memory
  response ordering now match the tested RTL behavior. Focused regressions
  accompany these changes; the parity tolerance stays at 5%.

The decode evidence contains **40 successful benchmark runs**, 20 backend
comparisons and 20 core-scaling comparisons. Recorded final validation has
**71 passing cases**: 26 CMU cases (17 parity, six XRT simulation, three
maximum-dimension/rounding), nine core parity, two DXA parity, 31 Python
numerical/measurement/report tests and three simulator unit cases. Across
all 28 parity cases, retired instructions match exactly and the largest
cycle gap is 4.77%. These are saved validation results, not physical FPGA runs.

## Person A deliverables: completed physical evaluation

1. **Existing Person A results are preserved.** Louis's pushed
   `person-a/array` commit `f1c5b4043a9ec4f9aba6916c0de20e26ed9f0652`
   already delivered CMU synthesis targets, 127,402 µm² of logic including
   the command block, and a reported 387 MHz pre-layout result. The earlier
   version of this handoff incorrectly described those results as missing.
   The original §8.6 is now carried into [cmu_design.md](cmu_design.md).
2. **Area and timing have been reconciled with the integrated configuration.**
   [cmu_physical.md](cmu_physical.md) records the complete CMU boundary,
   matched 32-KiB local memory per core, pinned tools, and reproducible
   400 MHz setup closure using combinational ABC optimization. The PE's
   cycle behavior is unchanged. Use these results for the final four-core
   comparison; preserve Louis's earlier table as historical evidence.
3. **Power and energy are complete for all ten matched four-core shapes.**
   [cmu_physical.md](cmu_physical.md) records active/idle logic power,
   gross and idle-subtracted logic energy, and separately labeled SRAM/RF/local
   memory access-and-leakage estimates. All workload captures pass their CPU
   reference, all accepted power reports converge, and refreshed RTL launches
   retain the unchanged 5% parity limit against the matched SimX study.
4. **Datapath costs are retained and explained.** Inter-COMPUTE gaps and
   non-overlapping C stores remain measured architectural costs. The physical
   follow-up changes no CMU pipeline latency. A baseline FEDP2K mask-width bug
   found during synthesis reconciliation is corrected and covered by a
   failing-before/passing-after synthesis test plus exact arithmetic cases.
5. **Evidence and report/presentation contributions are ready.** The
   [physical results](../results/cmu_physical/) contain tables, figures and a
   checksum-verified archive with netlists, filtered switching activity,
   constraints, reports, counters, logs and tool/source provenance. Use
   [the report and slide contribution](cmu_physical_contribution.md) in the
   joint deliverables. Original external `p8-runs` logs were unavailable;
   new reproducible integrated-configuration runs supply the final evidence.

The remaining joint task is editorial integration into the final report and
presentation. Optional stage/stall optimization and broader arithmetic work
are not prerequisites for the completed physical-cost comparison. Preserve
the documented pre-existing rounding diagnostic and measurement boundaries.

## Comparison limits to retain in the report

- Only the **four-core** study has equal installed MAC capacity (256 per
  cycle each). At two cores CMU has 256 versus WGMMA's 128; that experiment
  measures fixed-work scaling, not an equal-MAC comparison.
- Equal MAC capacity is not equal area. CMU adds operand/accumulator SRAMs.
  The new fused study disables L2/L3 and uses 32-KiB local memory per core
  for both backends; the older large-GEMM baseline uses different settings.
  Do not silently combine those datasets or reuse unmatched area numbers.
- CMU leads the seven smallest-M cases at four cores; WGMMA leads at
  M=64/K=256 and M=128/K=256. M=128/K=4096 is a near tie. Do not claim a
  universal CMU speedup. Small cycle advantages can be smaller than model
  discrepancies, as detailed in the study.
- Timings cover the full device launch but exclude host packing/transfers.
  Global validation copies and the different intermediate-data paths are
  included. Skinny WGMMA shapes cannot use all cores; stage/stall profiling
  would be needed to attribute the remaining full-occupancy scaling limit.
- This is a fused MLP microbenchmark, not full model-serving decode or
  FlashAttention. XRT simulation proves AFU integration, not FPGA hardware.
- The legacy library-based FP16 conversion had numerical success but timing
  parity failures. Its archived results are superseded. The optimized shared
  conversion and final kernels pass; the legacy path's residual timing error
  has not been separately revalidated.

## Evidence and reproduction

The [results directory](../results/cmu_decode_scaling/) includes raw-evidence
archive `evidence.tar.gz`, `results.csv`, `comparisons.csv`, `scaling.csv`,
`validation.csv` and the figure. The archive records workload/configuration
snapshots, source diffs/hashes, raw logs and validation checksums. Preserve
the archived provenance; its pre-commit source revision plus diff is
intentional, and labeled pre-fix failures are not final regression failures.

Use [PROJECT.md](../../PROJECT.md#run-the-full-system-cmu-regression) for
toolchain/XRT setup and
[the study's reproduction commands](cmu_decode_scaling.md#reproduce-and-audit)
to audit evidence, regenerate figures or rerun sweeps. Always refresh the
out-of-tree build with `../configure` before tests. Keep separate builds for
different configurations and retain the unchanged 5% parity gate.

The ABI-1 kickoff and older portions of `cmu_design.md`, `cmu_sequencer.md`
and `cmu_socket.md` contain historical pending-work statements. Use
`PROJECT.md`, the ABI-2 contract and the decode study for current integration
and evaluation status. Do not redo socket integration, fused kernels or the
decode sweeps merely because an older paragraph lists them as future work.

# Person A / Claude handoff — 2026-12-06

This is the Person B handoff on `person-b/cmu-command`, intended for Louis
(Person A) and Claude. Read the repository's [AGENTS.md](../../AGENTS.md) and
[PROJECT.md](../../PROJECT.md) first. The project is in final evaluation and
report preparation: the integrated accelerator and performance study exist;
physical-cost evaluation and the joint report/presentation remain.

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

## Person A: remaining work

1. **Check for existing physical-cost results in your own workspace.** None
   are delivered in this checkout. Bring any completed work into the shared
   branch before repeating it. The datapath itself is implemented; review
   its remaining follow-up rather than restarting it.
2. **Complete comparable area and timing evaluation.** The agreed plan in
   [cmu_design.md §5](cmu_design.md#5-measurement) uses Yosys/OpenSTA on the
   TCU and CMU under matched clock/process assumptions. The current synthesis
   catalogs have TCU entries but no named CMU entry; add the necessary DUT
   wrapper/catalog support. Account for instantiated MAC count, the tuned
   baseline's prefetch/deeper dispatch queues, and all SRAM capacity. Record
   configuration, tool/library versions, constraints, raw reports and
   reproducible commands, including achieved timing/frequency.
3. **Complete power and energy evaluation.** Follow the planned active-logic
   activity/SAIF flow and memory access-count × energy-per-access model.
   State the activity window, idle subtraction and energy source. SRAMs are
   blackboxed in the open-source synthesis flow: logic-only results do not
   include SRAM power, and SRAM area/energy estimates must be labeled. If a
   tool flow is unavailable, document that limitation and the supported
   estimate rather than asserting measured energy savings.
4. **Close datapath follow-up and preserve parity.** The older design note
   discusses inter-COMPUTE gaps and non-overlapping C stores as optimization
   opportunities. They are not missing functional blocks. Decide whether to
   retain and explain those costs or optimize them; any timing change needs
   matching RTL/SimX behavior, relevant regression reruns and refreshed
   affected performance results. Keep STORE retirement (write acceptance)
   distinct from FENCE visibility and each consuming core's cache sync.
5. **Deliver the physical-cost comparison and report/slides contribution.**
   Check in scripts, raw results, tables/figures and assumptions, then combine
   the area/frequency/energy findings with the performance study. Reconcile
   configurations before normalizing runtime or energy. Person B still owns
   performance interpretation, integrating these measurements, and their
   share of the joint report/presentation.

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

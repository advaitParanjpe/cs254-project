# CMU optimization experiments

Base: `ecf3291d9`, branch `experiment/cmu-optimizations`. All edits and experiments
run in a separate checkout, preserving concurrent work in the original checkout.
This branch evaluates three independent changes, each disabled by default, with
matching RTL and SimX implementations.

1. `VX_CFG_CMU_WRITE_WINDOW`: number of outstanding output readbacks (default 1,
   experiment 8). Every accepted output write still precedes a same-line read.
   FENCE waits for every read response before consumer cache synchronization.
2. `VX_CFG_CMU_PREFETCH_ENABLE`: independent operand-slot reservation while an
   ordered COMPUTE is active. It uses existing ingress protection and leaves
   command retirement counters unchanged. Software starts DXA after reservation.
3. `VX_CFG_CMU_EPILOGUE_ENABLE`: convert accumulator FP32 through ReLU/RNE FP16
   directly into operand A SRAM and export the identical P values for validation.
   H and P validation copies remain timed. General SIMT access to CMU SRAM is
   outside this experiment; the local path specializes the measured MLP.

Use separate configured build directories for variants. Compare baseline,
individual features, and their combination on identical four-core configurations.
Retain exact numerical checks and the unchanged 5% timing-parity limit. Report
simulation cycles separately from physical cost, which remains unmeasured.

## Protocol and workload scope

The prefetch register at `0x024` packs M in bits 15:0 and slot in bit 16.
A valid write is acknowledged only after the existing ingress accepts its
reservation. A read orders that posted write and reports the sticky error.
It does not increment submitted/retired command counts. Reservation may overlap
an active COMPUTE; normal LOAD retains priority. Software must issue DXA only
after reservation and must let compute release a slot before reusing it.

EPILOGUE is optional opcode 5. Its descriptor selects the reserved slot, M,
accumulator base, global P destination and 64-byte-aligned stride of at least
128 bytes. The operation supports the measured 64-column hidden layer. It
reads 16 FP32 values per accumulator row, applies `x > 0 ? x : 0`, converts
with round-to-nearest-even, writes 32-byte A operand beats, and exports pairs
as 64-byte P validation lines. Negative zero and NaNs become positive zero;
positive infinity, FP16 subnormals, overflow, and ties follow the scalar path.

Only one ordered command executes at a time. External DXA beats are backpressured
while epilogue owns the operand-ingress port. The fused kernel waits for stage-0
STORE/FENCE before epilogue, reserves the destination slot, waits for epilogue,
and then issues B DXA. Thus no outstanding stage-0 transfer can overwrite P.
Epilogue completion means local A writes and posted P exports were accepted;
the final FENCE still supplies global visibility.

Every output write is followed by its own same-address read, even with an
8-entry window. A pending not-yet-issued read and every outstanding response
must drain before FENCE starts cache synchronization. Read response data is
unused; response counting permits different banks to complete out of order.
The SimX socket consumes responses only when the model asserts readiness.

H and P remain host-validated and their exports remain inside the timed launch.
The reported logical intermediate payload falls from 12 to 6 bytes per element
with local activation. This is an algorithmic payload count, excluding visibility
readbacks, cache effects, and command traffic. It is not a claim that total
measured DRAM traffic halves. Each raw result also records memory reads/writes.
The workload still uses deterministic dyadic inputs and exact H, P and Y checks.

## Reproduction

From a fresh out-of-tree directory under this checkout:

```sh
../configure --xlen=32 --tooldir=/path/to/tools-v3.0.1
make -C sw/kernel
make -C sw/runtime/stub
python3 ci/cmu_optimization_compare.py --variant combined \
  --drivers simx rtlsim --output /path/to/new-results
```

Use separate build directories for `baseline`, `write-window`, `prefetch`,
`epilogue`, and `combined`. The runner rejects variant changes within a build,
checks compiled flags, retains raw logs and hashes, checks every output, and
requires identical instruction counts and at most 5% RTL-relative cycle error.
The default sweep is the same ten shapes used in the saved decode study.
`--drivers xrt --shapes 33x192 128x256` exercises the AFU integration path.

Run `bash ci/test_cmu_optimizations.sh` from a configured build for randomized
window/backpressure tests, exhaustive finite FP16 midpoint checks in RTL, and
command tests with 1–4 clients and features both enabled and disabled. Each
configuration is rebuilt cleanly to avoid stale Verilator C++ object flags.
The CI catalogs also include independent-feature and combined parity cases.

No physical area, power, or achievable-frequency result is implied by these
cycle measurements. The epilogue adds conversion logic and the write window
adds outstanding-transaction state; those costs need a separate synthesis study.

## Measured results and status

The combined configuration passes exact numerical checks and the unchanged
5% timing-parity gate on all ten shapes. Across all five configurations, all
100 workload runs pass numerical checks and 49 of 50 timing pairs pass.
The baseline SimX cycles exactly reproduce the saved pre-experiment decode study.

| M | K | Baseline RTL cycles | Combined RTL cycles | Speedup |
|---:|---:|---:|---:|---:|
| 1 | 64 | 10,429 | 9,026 | 1.155× |
| 1 | 256 | 15,470 | 12,066 | 1.282× |
| 1 | 1024 | 35,588 | 24,456 | 1.455× |
| 1 | 4096 | 116,612 | 74,445 | 1.566× |
| 4 | 256 | 17,918 | 12,459 | 1.438× |
| 16 | 256 | 27,735 | 14,070 | 1.971× |
| 33 | 192 | 40,405 | 15,356 | 2.631× |
| 64 | 256 | 69,730 | 21,582 | 3.231× |
| 128 | 256 | 125,550 | 31,670 | 3.964× |
| 128 | 4096 | 459,500 | 218,446 | 2.103× |

These are simulated cycles at the same four-core configuration and installed
CMU MAC count, relative to the original CMU baseline. They do not represent
comparison against a newly measured WGMMA implementation or a physical clock rate.

Independent-feature findings:

- The 8-entry output window improves all ten RTL shapes; its largest gain is
  1.207× at M128/K256. Small-row gains are modest because few lines are written.
- Prefetch improves all ten RTL shapes; its largest gain is 1.545× at M1/K4096.
- Local epilogue reaches 1.895× at M128/K256, but M1/K4096 regresses by 0.352%
  (116,612 to 117,023 RTL cycles). Keep the independent switches for such tradeoffs.
- **Epilogue-only M1/K64 remains a timing-parity failure:** 10,032 SimX versus
  9,518 RTL cycles, a 5.400% gap, with identical instructions and correct output.
  Its root cause is unresolved. The strict CI case remains enabled, with no
  tolerance increase or expected-failure suppression. This experimental branch
  therefore does not have a fully passing parity matrix and is not merge-ready.

Moving the epilogue check inside the existing thread-0 block removes redundant
SIMT split/branch/join work from other warps. The final combined maximum parity
gap is 4.467%. Earlier failed measurements are retained under `initial-control/`;
those are superseded by the top-level variant folders. Baseline, window-only,
and prefetch-only kernels are byte-identical before and after this control fix.

Validation also includes the combined XRT/AFU path at M33/K192 and M128/K256,
and a four-core GEMM ownership handoff through SimX, RTL and XRT. Handoff
instructions match and its SimX/RTL cycle gap is 3.407%. Unit tests cover window
sizes 1, 3 and 8, randomized stalls and response ordering, 1,233,856 conversion
reference checks (including every finite FP16 midpoint in RTL), and command
control with 1–4 clients, both enabled and disabled. The full unit suite passes
for both XLEN32 and XLEN64, including epilogue output addresses above 32 bits
in the XLEN64 configuration.

After the main sweep, explicit address-width casts were added to the epilogue
RTL for XLEN64 portability. Both unit suites were rebuilt, and combined M1/K64
and M128/K256 were rerun in SimX and RTL. Every recorded counter exactly matches
the main sweep; `final-width-check/` captures the final source and this comparison.
The original sweep manifests retain the source hashes used for those runs.

Raw logs, build/source hashes, kernel hashes, combined CSV and parity summaries
are in [`docs/results/cmu_optimizations`](../results/cmu_optimizations/).
`summary.json` records the failing pair explicitly. Physical synthesis remains
unmeasured; the recommended next comparison is the validated combined mode,
while separately investigating the epilogue-only small-shape model discrepancy.

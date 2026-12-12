# Decode shapes and two/four-core evaluation

The fused MLP decode/scaling milestone extends the existing four-core comparison
to ten shapes on two and four cores. All 40 SimX runs pass the shared CPU
reference for H, bit-exact FP16 P and Y. The analysis verifies raw logs, compiled
configuration stamps, source hashes and every CSV field before producing 20
backend comparisons and 20 two-to-four-core scaling comparisons.

This milestone adds audited experiment coverage and optimizes the shared
device FP16 conversion. It also corrects a duplicated SimX socket-memory
delay, arbitration differences, TCU backpressure and memory-response ordering
exposed by the new full-size parity checks.

The follow-up [physical evaluation](cmu_physical.md) reconciles this
configuration with the current RTL, closes component setup timing at 400 MHz,
and supplies activity-based logic power and separate memory-energy estimates.
Its refreshed four-core RTL captures are checked against this archived SimX
study; the original 40-run dataset below is preserved.

## Experiment contract

The workload is the [single-launch fused MLP](cmu_fused.md):
`H=A[M,K]×B[K,64]`, `P=FP16(ReLU(H))`, `Y=P[M,64]×W[64,64]`.
All shapes use the same deterministic signed dyadic input functions and seeds,
with no warmup. K is a multiple of 64; this experiment does not test K tails.
M=1 is GEMV, M=4/16 are skinny shapes, M=33 exercises a partial WGMMA CTA,
and M=64/128 are occupancy controls. K=4096 exercises the supported upper bound.

Both backends use one cluster/socket, eight threads, eight warps per core,
issue width one, dispatch depth eight, one DXA engine, a private 16-KiB
write-back L1 data cache per core and 32-KiB local memory per core. L2/L3 are
disabled. The shared instruction cache, single L1 fabric memory port and
external memory configuration stay fixed; complete resolved settings are in
the archived configuration stamps.

| Cores | CMU FP16 MAC/cycle | WGMMA FP16 MAC/cycle | Aggregate L1 data / local memory per backend |
|---|---:|---:|---:|
| 2 | 256 | 128 | 32 / 64 KiB |
| 4 | 256 | 256 | 64 / 128 KiB |

WGMMA has one eight-lane TCU block per core, with eight dense FP16 products
per lane under FEDP2K, B prefetch enabled and depth two. CMU has one 16×16
array plus its additional 64-KiB operand and 32-KiB accumulator SRAMs.
**Only four cores have equal installed MAC capacity.** Two cores preserve
the per-core design to measure fixed-work scaling. Increasing TCU blocks
independently would violate the RTL's block-count/issue-width assertion and
the kernel's issue-width-one contract.

These are installed peak capacities, not sustained throughput or equal area.
The two-to-four-core change also doubles private cache/local-memory capacity.
CMU launches one full-core CTA; WGMMA launches `ceil(M/32)` CTAs, each
covering 32 rows and reserving a full core. `max_participating_cores` is the
upper bound `min(cores, CTAs)`, not a sampled hardware utilization counter.
M≤32 uses at most one WGMMA core, M=33/64 at most two, and M=128 can use all four.

Cycles cover the whole device launch: dispatch/startup, both GEMMs, SIMT
activation/conversion, transfers and synchronization. Host packing, CPU
validation and host buffer transfers are excluded. WGMMA packs A/B/W on the
host and keeps P in local memory while retaining a global validation copy;
CMU reloads global P through DXA. These existing layout/traffic differences
are part of the compared implementations, as detailed in the fused contract.
The timed global intermediate outputs support CPU validation, so these results
characterize the implemented benchmark, not the minimum traffic of a production
fused MLP.

Useful MACs are `M×64×(K+64)`. The `executed_macs` field counts dense tile
work: WGMMA uses M rounded up to 32; CMU streams exactly M rows. It excludes
array fill/drain bubbles and does not measure physical switching activity.
Useful MAC utilization divides useful work by launch cycles and installed
peak capacity. Memory counters are whole-workload off-chip request counts,
including cache effects and instruction fetches, not intermediate byte counts.

## Implementation and timing changes

All three fused kernels use the same inline FP32-to-FP16 conversion after
ReLU. Integer rounding implements round-to-nearest, ties-to-even, including
normal/subnormal transitions, underflow, overflow, signed zero and quiet
NaN payloads. The independent host reference retains its native `_Float16`
cast. A native C++ test checks every half encoding, every finite half rounding
midpoint and its neighboring FP32 values with both signs, plus one million
random FP32 bit patterns: 1,256,000 conversion and ReLU checks in total.
The target compiler no longer emits `__truncsfhf2` calls in these kernels.

The two-core M=128/K=256 CMU launch drops from 78,997 to 33,949 retired
instructions. Its RTL cycles fall from 198,796 to 124,417, a **37.4% reduction
(1.598× speedup)**. These are before/after RTL measurements with unchanged
hardware and input data; the SimX-only socket change cannot cause this RTL
improvement. The optimization is applied to WGMMA and WMMA as well, so the
backend comparison below charges each implementation the improved conversion.

Separately, the accelerator branch of `sim/simx/socket.cpp` had both the
memory arbiter's default one-cycle request/response delays and explicit
one-cycle boundary slices. RTL `VX_socket.sv` has one registered output per
direction (`REQ_OUT_BUF=3`, `RSP_OUT_BUF=3`). The model now sets the arbiter's
internal delays to zero and retains both boundary slices, priority arbitration
and backpressure. This branch has at least three inputs; its single-input
bypass is not involved. No RTL, array timing, cache timing or parity tolerance
is changed by that correction. Traces previously showed CMU output-write intervals of 31 SimX
cycles versus 29 RTL cycles, consistent with the duplicated round-trip delay.

The scoreboard model also used greedy-then-oldest selection where RTL uses
sticky round-robin for at most eight warps per issue lane and sticky matrix
arbitration above that. The model now matches those policies and changes
priority only when operand collection accepts a warp. A direct comparison
against the RTL arbiters checks 599,394 grants across widths 1, 2, 4, 8, 9 and
16 with randomized requests, backpressure, idle cycles and resets.

Memory request arbitration likewise advanced round-robin priority on rejected
sends and selected requester one first after reset. RTL starts with requester
zero and advances on acceptance. A regression reproduces the old dependence
of accepted request order on stall duration and checks the corrected order
over 32 stall durations.

The TCU dispatcher now samples its input capacity before the consuming TCU
runs. This matches the registered ready signal of RTL's two-entry lane skid
buffer: a full buffer cannot accept a replacement on the cycle its head is
consumed. Matching first-operation traces recover the missing one-cycle stall
and the subsequent full-warp issue cadence.

Finally, RTL simulation's memory platform retires requests in arrival order
within each external memory bank, including writes. SimX previously returned
reads directly in DRAM completion order. A younger row hit could therefore
bypass an older miss, shortening cold DXA transfers. The model now queues
completed requests per bank, retires at most one per bank per cycle, and
preserves the existing uncontended response latency. The focused regression
uses deliberately reordered DRAM completions and covers independent banks,
writes, output backpressure and outstanding callbacks across reset. It fails
on the previous implementation and passes on the correction, including
address/undefined-behavior sanitizer checks. These changes affect simulator
timing only; processor RTL and parity tolerances are unchanged.

The original library-conversion workload exposed an additional modeling gap:
CMU full-size parity was 5.85%/5.79% at two/four cores, and remained
5.32%/5.19% after correcting only the socket delay. Much of the residual drift
was in the branch-heavy SIMT activation routine. The conversion optimization
is a measured software improvement, **not a claim that this residual model
error is fixed**. That legacy conversion path has not been revalidated after
these model corrections; the initial SimX results are superseded
and are not used as a performance baseline. The final kernels must still
pass the unchanged full-size parity gates.

## Results

Measured on 2026-12-06, XLEN=32, pinned v3.0.1 toolchain. Each entry is one
deterministic simulation, not an average over physical hardware samples.
CMU speedup is WGMMA cycles divided by CMU cycles; values below one favor WGMMA.

| M / K | 2-core CMU cycles | 2-core WGMMA cycles | 4-core CMU cycles | 4-core WGMMA cycles | 4-core CMU speedup |
|---|---:|---:|---:|---:|---:|
| 1 / 64 | 10,569 | 38,197 | 10,919 | 38,178 | 3.496× |
| 1 / 256 | 15,610 | 48,518 | 15,941 | 48,564 | 3.046× |
| 1 / 1024 | 35,860 | 89,091 | 36,182 | 89,167 | 2.464× |
| 1 / 4096 | 117,093 | 253,435 | 117,439 | 253,513 | 2.159× |
| 4 / 256 | 18,090 | 48,869 | 18,430 | 48,908 | 2.654× |
| 16 / 256 | 28,086 | 50,115 | 28,373 | 50,199 | 1.769× |
| 33 / 192 | 41,103 | 56,030 | 41,384 | 56,369 | 1.362× |
| 64 / 256 | 70,696 | 60,769 | 71,233 | 63,524 | 0.892× |
| 128 / 256 | 127,749 | 118,805 | 128,254 | 106,609 | 0.831× |
| 128 / 4096 | 461,928 | 532,803 | 462,121 | 476,080 | 1.030× |

![Decode comparison and fixed-work scaling](../results/cmu_decode_scaling/decode-scaling.svg)

At four cores, CMU clearly leads the seven smallest-M cases, including a
2.16–3.50× advantage for M=1. WGMMA leads at 64/256 and 128/256 by
1.12× and 1.20×, respectively. The 128/4096 result is a near tie: its 3.0% predicted CMU advantage
is too small to establish a robust winner given the observed model gaps.
This rejects a blanket CMU speedup claim and identifies the crossover
within the tested shapes. Passing a 5% parity gate does not bound every
backend ratio's error to 5% or validate every untested shape's cycle prediction.
For example, at two cores and 128/256, direct RTL takes 124,417 CMU cycles
and 123,798 WGMMA cycles: only a 0.5% WGMMA advantage. The corresponding
SimX prediction is 7.5%; this two-core comparison should also be treated as
a near tie, not a robust performance win.

Two-to-four-core WGMMA speedup is 1.114× at 128/256 and 1.119× at 128/4096.
It is approximately flat for M≤33 (within 0.7%); M=64/K=256 is 4.5% slower
on four cores and still supplies only two CTAs. CMU gains no compute
capacity from its one CTA and one array: four cores cost 193–537 additional
cycles, a 0.04–3.31% slowdown across these shapes. Limited CTA parallelism explains why skinny WGMMA
shapes cannot exploit all installed units. Shared transfer/memory resources
and launch overhead may limit full-occupancy scaling, but these measurements
do not isolate their contributions; that would require stage/stall profiling.
Small deterministic cycle differences are not statistical noise estimates.

## Reproduce and audit

From the repository root, use separate configured build directories per core
count. The output path must be new; failed or completed evidence is never
silently overwritten. `--decode-shapes` selects the ten shapes above.

```bash
mkdir -p build_decode_2 build_decode_4
cd build_decode_2
../configure --xlen=32 --tooldir=/path/to/tools-v3.0.1
python3 ci/cmu_fused_compare.py --profile=wgmma-scaling --cores=2 --decode-shapes --output=decode-results
cd ../build_decode_4
../configure --xlen=32 --tooldir=/path/to/tools-v3.0.1
python3 ci/cmu_fused_compare.py --profile=wgmma-scaling --cores=4 --decode-shapes --output=decode-results
python3 ci/cmu_decode_report.py ../build_decode_2/decode-results decode-results --output=decode-report --plot
```

Plotting requires Matplotlib; omit `--plot` to generate only the CSV tables
with the Python standard library. The existing `wmma-single` and
`wgmma-equal-mac` profiles retain their default configurations.

The tracked [evidence archive](../results/cmu_decode_scaling/evidence.tar.gz)
contains `2core/` and `4core/` directories with full raw logs, result CSVs,
manifests, source diffs, workload/configuration source snapshots and compiled
configuration stamps. Its `validation/` directory contains the final regression
logs, parity CSV and a checksum manifest, plus explicitly labeled pre-fix
evidence. Manifests include kernel binary hashes; binaries are
rebuilt from the recorded sources rather than archived. Source revision plus
the archived diff identifies tracked implementation state; snapshots retain
the exact workload and measurement-runner contents. Validation/report code
is versioned in `ci/`. The recorded diff includes the shared conversion and
timing-model changes, including memory response ordering; processor RTL is unchanged.

From a refreshed configured build directory, audit the saved evidence without
running the simulators:

```bash
mkdir decode-evidence
tar -xzf ../docs/results/cmu_decode_scaling/evidence.tar.gz -C decode-evidence
python3 ci/cmu_decode_report.py decode-evidence/2core decode-evidence/4core --output=verified-report --plot
python3 -m pytest ci/test_cmu_activation.py ci/test_cmu_fused_compare.py ci/test_cmu_decode_report.py -q
python3 ci/testcase.py lint
```

The report rejects incomplete experiments, mixed source revisions/configuration
or shapes, duplicate/missing runs, altered source/log/stamp checksums and CSV
values that disagree with the raw logs. It also checks requested backend/shape,
validated output count, expected padding/payload, positive instruction/cycle
counts and memory-request consistency. The runner checks resolved compile
definitions, including XLEN, core/socket counts, issue geometry and MAC geometry.

Machine-readable outputs:
[all results](../results/cmu_decode_scaling/results.csv),
[backend comparisons](../results/cmu_decode_scaling/comparisons.csv),
[core scaling](../results/cmu_decode_scaling/scaling.csv),
[RTL parity validation](../results/cmu_decode_scaling/validation.csv).

## Integration validation

The catalog adds full M=128/K=256 CMU and WGMMA parity cases for both core
counts, plus a two-core XRT M=33/K=192 case. The two-core M=128 WGMMA case
requires two waves of CTAs and exercises reuse of core-local resources;
the four-core case exercises all four units. Run from refreshed builds with
the pinned toolchain and the XRT UUID dependencies described in `PROJECT.md`:

```bash
OBJCACHE= VX_XLEN=32 THREADS=4 python3 -m pytest ci -m cmu -k 'scaling and 2core' --strict-markers -v -s
OBJCACHE= VX_XLEN=32 THREADS=4 python3 -m pytest ci -m cmu -k 'scaling and 4core' --strict-markers -v -s
```

Final validation passes all 26 CMU catalog cases: 17 SimX/RTL parity checks,
six XRT integration cases and three maximum-dimension/rounding cases. The
nine selected core parity cases and both DXA copy/multicast parity cases also
pass. All 28 parity cases have identical retired instruction counts and cycle
gaps within the unchanged 5% limit; the largest observed gap is 4.77%.

The new full M=128/K=256 parity gates pass with these results:

| Backend / cores | Retired instructions (both) | SimX cycles | RTL cycles | Cycle gap |
|---|---:|---:|---:|---:|
| CMU / 2 | 33,949 | 127,749 | 124,417 | 2.68% |
| WGMMA / 2 | 104,672 | 118,805 | 123,798 | 4.03% |
| CMU / 4 | 33,949 | 128,254 | 125,550 | 2.15% |
| WGMMA / 4 | 104,736 | 106,609 | 110,654 | 3.66% |

The 31 Python numerical/measurement/report tests and three focused simulator
unit cases pass, bringing the recorded final validation total to 71 cases.
These include the 1,256,000-value conversion check and 599,394 comparisons
against the RTL issue arbiters. The memory-order regression also passes with
address/undefined-behavior sanitizers. Catalog lint validates 691 cases across
37 categories, and both software/simulator boundary checks pass.

The archive's `validation/manifest.json` records checksums for the logs and
parity CSV. `baseline-library-conversion.log` preserves the old kernel's
numerical success and timing-parity failures; `memory-order-before.log`
preserves the expected failure of the old memory model. Neither is a final
validation failure. The 40 benchmark runs and all final regression groups
complete successfully on the implementation reported here.

Area/timing/power remain Person A's work. Final joint reporting should retain
these capacity, occupancy and timing-window limits; this study does not
reproduce Virgo's area/energy claims or cover full model-serving decode.

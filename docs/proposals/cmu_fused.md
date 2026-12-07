# Fused CMU MLP workload

`tests/regression/cmu_fused` implements a two-layer MLP in one device launch:

```
H = A[M,K] × B[K,64]                FP16 inputs, FP32 accumulation
P = FP16(ReLU(H))                  SIMT activation and conversion
Y = P[M,64] × W[64,64]             FP16 inputs, FP32 accumulation
```

M is 1–128; K is a multiple of 64 from 64–4096. The first GEMM alternates
the two operand slots and accumulates across K tiles. The second clears the
accumulator and reuses slot zero. One workgroup reserves a full core; this is
a correctness workload, not a multicore scaling or tuned overlap experiment.

The workload satisfies the required fused-kernel scope with an MLP rather than
FlashAttention. It does not implement attention or softmax. A matched TCU workload and
comparison runner are described below.
Both GEMMs and the SIMT activation execute within the same launch, without a
host readback or relaunch between stages.

## Ownership and traffic

After the first CMU STORE, the issuing core fences before reading H. SIMT lanes
write P into global memory, synchronize, and issue another CMU fence to flush
write-back L1 data before DXA reads P. DXA loads P and W into the operand SRAM;
the final STORE is fenced before the kernel completes. No direct SIMT access
to the DXA-only operand SRAM is assumed.

For each of M×64 intermediate elements, the logical global-memory payload is
4 bytes written by the CMU, 4 bytes read by SIMT, 2 bytes written by SIMT, and
2 bytes read by DXA: 12×M×64 bytes. The application prints this payload; it is
not a measured DRAM-byte count (cache lines and write allocation can add
traffic). The execution window includes both GEMMs, activation, conversion,
DXA transfers, and all fences. The comparison runner below measures this same execution window.

## Correctness

The host independently computes both GEMMs using FP32 FMA, applies ReLU, and
rounds the intermediate to FP16. It checks every H element, every FP16 P bit
pattern, every Y element, and CMU status. Deterministic signed fractional
inputs exercise positive and negative activation inputs and zero outputs.
The chosen dyadic inputs allow exact FP32 comparison.

The CMU catalog includes:

- `parity-fused-gemv`: M=1, K=64, default cache policy.
- `parity-fused-partial`: M=17, K=192, write-back L1; partial rows,
  accumulation, operand-slot reuse, and SIMT-to-DXA visibility.
- `afu-fused`: the same partial workload through XRT simulation.
- `fused-rounding-boundary`: M=128, K=4096 in SimX; maximum supported
  dimensions and 1,656 positive intermediate values requiring FP16 rounding.

From a configured build directory with the pinned toolchain and Python test
dependencies installed:

```bash
../configure --xlen=32 --tooldir=/path/to/tools-v3.0.1
OBJCACHE= VX_XLEN=32 python -m pytest ci -m cmu -k fused --strict-markers -v -s
```

XRT simulation also requires UUID headers/libraries as described in
[PROJECT.md](../../PROJECT.md#run-the-full-system-cmu-regression).

## Validation results

Validated on 2026-12-06 with the pinned v3.0.1 toolchain, XLEN=32, eight
threads and four warps. All four catalog cases pass; every intermediate and
final output matches the CPU reference exactly.

| Case | Instructions (both models) | SimX cycles | RTL cycles | Gap |
|---|---:|---:|---:|---:|
| M=1, K=64 | 1,923 | 10,161 | 10,003 | 1.58% |
| M=17, K=192 | 11,727 | 46,763 | 46,350 | 0.89% |

XRT simulation passes M=17, K=192 with 1,088 output elements, zero errors,
11,727 instructions and 46,830 cycles. The maximum-shape SimX case passes
8,192 output elements, zero errors, 87,565 instructions and 618,411 cycles.
These are correctness/parity measurements, not matched-baseline speedups.

Local logs: `build_cmu/cmu-fused-suite.log` (two parity cases and XRT) and
`build_cmu/cmu-fused-boundary.log` (maximum shape). The final test catalog
lint and `git diff --check` also pass.

## Matched TCU workload and comparison runner

`tests/regression/tcu_fused` uses dense WMMA with FP16 inputs and FP32
accumulators. Four warps distribute output tiles within one full-core
workgroup. Both GEMMs and the SIMT ReLU/FP16 conversion run in the same
launch. The host program and CPU reference are shared with `cmu_fused`,
including exact validation of H, P and Y. Inputs and weights have identical
logical values and row-major layouts; no host transpose is excluded from
one backend's execution window.

TCU rounds M up to its WMMA tile height. The host zero-pads A and allocates
H/P/Y for those rows; both GEMMs and activation process the rounded rows.
The application reports logical intermediate payload (12×M×64 bytes) and
materialized payload (12×rounded-M×64 bytes) separately. CMU materializes
only M rows. These payloads count each logical stage transfer once; repeated
TCU tile reads and cache effects are reflected in the measured memory
requests, not in this payload formula.

This is a workload-matched single-core baseline, not the tuned WGMMA or
equal-MAC comparison. CMU and TCU retain their respective default compute
capacities. Equal-MAC and multicore sweeps remain a separate milestone.

From `build_cmu/`, after refreshing the generated tree:

```bash
../configure
python3 ci/cmu_fused_compare.py --driver=simx --output=fused-comparison
```

The default sweep is M/K=1/64, 17/192, and 128/256. Use `--shapes 16x64
128x4096` to select other valid shapes. `--driver=rtlsim` or `--driver=xrt`
uses the same workloads. The output directory must be new, so a failed or
successful run cannot silently overwrite earlier evidence.

The runner fixes one cluster/core/socket, eight threads, four warps,
write-back L1 and dispatch depth eight for both backends. It enables memory
performance counters and records whole-launch device cycles and retired
instructions, including dispatch/startup, both GEMMs, activation, transfers,
and synchronization. CPU reference checking and host buffer transfers are
not device instructions. CMU's visibility fences remain in the measured
workload. TCU synchronizes the warps sharing its core's L1.

Each run saves raw logs, a CSV, a manifest with commands/configuration/source
revision and dirty status, the tracked source diff, and copies of both
workload source directories. Memory reads/writes are whole-workload off-chip
request counts, including instruction fetches and cache effects; they do not
isolate intermediate traffic and are not labeled as intermediate DRAM bytes.
The runner rejects missing/inconsistent counters and failed correctness
checks before adding a result row.

The CMU catalog also contains TCU GEMV and partial-row parity cases, a
write-back XRT case, and the maximum-shape FP16-rounding case. Run them with:

```bash
OBJCACHE= VX_XLEN=32 python -m pytest ci -m cmu -k tcu-fused --strict-markers -v -s
python -m pytest ci/test_cmu_fused_compare.py -q
```

### TCU validation results

Validated on 2026-12-06 with the pinned v3.0.1 toolchain, XLEN=32, eight
threads and four warps. All four new catalog cases pass, as do seven
comparison-parser checks and catalog lint (678 catalog cases).

| Case | Instructions (both models) | SimX cycles | RTL cycles | Gap |
|---|---:|---:|---:|---:|
| M=1, K=64 | 9,407 | 26,986 | 26,733 | 0.95% |
| M=17, K=192, write-back L1 | 42,783 | 118,873 | 118,384 | 0.41% |

The XRT partial-row workload and SimX M=128/K=4096 rounding workload also
pass exact intermediate/final validation. Raw validation log:
`build_cmu/fused-tcu-suite.log`. These parity checks do not enable memory
performance counters; use the comparison results for matched measurements.

### Initial single-core measurements

SimX, 2026-12-06, default runner sweep with memory counters enabled. All six
runs pass the shared CPU reference. Each number is from one deterministic
simulation run, not an average over hardware samples.

| M/K | CMU cycles | TCU cycles | CMU memory reads/writes | TCU memory reads/writes |
|---|---:|---:|---:|---:|
| 1/64 | 10,161 | 26,986 | 420 / 71 | 423 / 116 |
| 17/192 | 46,763 | 118,873 | 1,034 / 231 | 1,923 / 281 |
| 128/256 | 287,571 | 741,872 | 3,866 / 1,341 | 12,617 / 1,321 |

| M | Logical intermediate bytes | CMU materialized bytes | TCU materialized bytes |
|---|---:|---:|---:|
| 1 | 768 | 768 | 6,144 (8 rows) |
| 17 | 13,056 | 13,056 | 18,432 (24 rows) |
| 128 | 98,304 | 98,304 | 98,304 (128 rows) |

CMU has lower cycle counts in these configurations. Padding penalizes TCU
on skinny/partial shapes; repeated operand loads also increase memory reads.
At full M, both workloads have the same materialized intermediate payload,
but TCU still issues more whole-workload memory reads. These counters alone
do not attribute the extra reads to a specific operand or stage. The result
does not establish an equal-area/equal-MAC architecture speedup: the WMMA
baseline is untuned and the compute capacities differ.

Raw logs, `results.csv`, `manifest.json`, `source.diff` and source snapshots
are in `build_cmu/fused-comparison/`. Reproduce them with the runner command
above and a fresh output directory.


## Tuned WGMMA and equal-MAC comparison

`tests/regression/wgmma_fused` adapts the packed, double-buffered SS schedule
from `sgemm_tcu_wg_tuned`. Eight warps form a 4×2 arrangement of 8×32
output tiles: each CTA computes 32×64 rows/columns, with K=64 per DXA stage.
Inputs A, B and W are packed by the host into contiguous block-major stages;
host packing is outside the device measurement window, as in the tuned GEMM
baseline. Partial M is zero-padded to 32 rows. Each CTA owns both layers for
its rows, so different cores need no cross-core intermediate handoff.

After the first GEMM, SIMT reads H, applies ReLU and FP16 rounding, and writes
P directly into the local-memory A layout for the second GEMM. A row-major
global P copy remains for exact host validation. The second layer DXAs W
and consumes local P. All warps rendezvous before buffers are reused.
H, P and Y (including padded zeros) are checked by the shared CPU reference.
No intermediate values are synthesized by the host or supplied to the kernel.

The WGMMA materialized global intermediate payload is 10×padded_M×64 bytes:
H store/read and P validation store. Local P store/read adds 4×padded_M×64
bytes within local memory. CMU's payload remains 12×M×64 bytes, including
its DXA reload of P. The runner's `logical_intermediate_bytes` retains the
12×M×64 reference materialization convention; it is not a measured traffic
counter. All actual instructions, transfers, packing of P, and synchronization
inside the launch are charged to their respective backend.

Run from a separately configured evaluation build directory:

```bash
python3 ci/cmu_fused_compare.py --profile=wgmma-equal-mac --output=equal-mac
```

The original `wmma-single` profile remains the default. The new profile fixes
four cores in one socket/cluster, eight threads, eight warps, issue width one,
four write-back L1 data caches, one DXA engine, dispatch depth eight and 32 KB
local memory per core on both sides. Other cache/memory parameters retain the
recorded configuration defaults. CMU has one 16×16 array (256 FP16 MACs);
WGMMA has one eight-lane TCU block per core, with FEDP2K doubling the dense
FP16 dot product from four to eight products per lane (4×8×8 = 256 MACs).
WGMMA enables B prefetch at depth two. CMU's operand/accumulator SRAMs remain
additional resources; equal installed MAC capacity does not mean equal area.
Cycles are simulator cycles, with no frequency/area/power normalization.

CMU uses one full-core CTA; WGMMA distributes independent 32-row CTAs over
available cores. M≤32 therefore exercises only one of the four installed
WGMMA units, while M=128 supplies four CTAs. Useful MAC utilization uses the
installed 256 MAC/cycle denominator even when units are idle. Executed MACs
include WGMMA row padding; CMU streams exactly M rows. These runs are a
fixed-capacity comparison, not a 1/2/4-core scaling study.

The CMU catalog includes four-core WGMMA GEMV and M=33/K=192 parity cases,
an XRT case at M=33/K=192, and a SimX M=128/K=4096 rounding-boundary case:

```bash
OBJCACHE= VX_XLEN=32 python -m pytest ci -m cmu -k wgmma-fused --strict-markers -v -s
```

## Decode/scaling milestone

The [decode and two/four-core study](cmu_decode_scaling.md) extends this
contract with ten shapes, audited raw evidence and regenerated figures.
`--profile=wgmma-scaling --cores=2|4 --decode-shapes` keeps WGMMA's per-core
geometry fixed; only four cores match CMU's installed MAC capacity.

All three device kernels now share `cmu_fused/activation.h`, which converts
FP32 to FP16 with round-to-nearest, ties-to-even using integer operations.
It removes the target runtime conversion call while preserving subnormals,
overflow, signed zero and quiet NaN payloads. ReLU is applied before conversion.
The host reference still uses a native `_Float16` cast. The standalone numerical
test checks 1,256,000 values, including every finite FP16 rounding boundary
and its adjacent FP32 values. Earlier cycle tables describe the previous
library-conversion implementation; use the decode study for current results.

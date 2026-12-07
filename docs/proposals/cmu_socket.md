# CMU socket integration and ABI 2

The socket owns one CMU shared by its cores. ABI 2 replaces the idle-only
command interface with an ordered FIFO of descriptor snapshots. This document
specifies the implemented integration and its current validation coverage.

## Software interface

The 4 KiB aperture at `VX_CMU_MMIO_BASE` bypasses L1. The request port supplies
the socket-local core identity; software cannot select another core's staging
registers. Accesses are aligned scalar 32-bit operations. A core serializes its
own callers. Descriptor words 0 through 8 are tag, slot, M, accumulator row,
accumulate, N chunks, destination low/high and destination row stride. Remaining
words are reserved and must be zero. Constants live in `VX_types.toml`.

LOAD reserves an operand stage; DXA separately transfers A and B into that
stage. COMPUTE waits for both operands, executes the stage and releases it.
STORE retires after its final output write is accepted. FENCE is queued and
executes in the backend. Submission snapshots all words, increments the issuing
core's SUBMIT_COUNT, and backpressures a full FIFO without dropping a doorbell.
DONE_COUNT counts ordered retirements for that core. DONE_TAG and DONE_ERROR
describe its last retirement. ERROR preserves the first error until explicitly
cleared with a zero write. SLOT_STATUS exposes landed and locked masks.

Waits capture a submission target and compare counters modulo 2^32, with fewer
than 2^31 outstanding commands. A successful wait also checks sticky ERROR.
Completion is always later than dispatch, including LOAD and FENCE.

## Data path and synchronization

DXA destination bit 16 selects CMU operand SRAM; low 16 bits are its byte
offset. Each 32-byte operand row passes through the existing ingress checks.
The final transfer beat carries the existing DXA completion bit. A uses bank
`2*slot`, B uses bank `2*slot+1`. The first integrated configuration uses eight
threads, 32-bit XLEN and a 32-byte DXA row.

C writes enter the socket's normal memory arbiter after DXA. The initial
implementation conservatively follows every output line write with a read of
that same line on the same port and waits for its response before issuing the
next line. This establishes ordering for every destination line, including
different memory banks; it is intentionally not a performance optimization.
STORE retirement can precede the final read response. FENCE waits for that
response, then flushes the issuing core's L1 path through a memory-channel
request before retiring. Other consumers issue their own FENCE before reading.
All SimX module communication uses channels, including cache synchronization.

Software owns output buffers exclusively while CMU writes are pending. Dirty
CPU aliases must be flushed before handoff. Reset does not retract accepted
writes; reset recovery must quiesce the memory system before reusing buffers.
Direct host-memory writes or reads are forbidden in the CMU model.

## Validation

Validated December 5, 2026, with XLEN=32, eight threads, one core, four warps,
CMU enabled and dispatch queue size eight. All four full-system parity cases
pass the existing 5% cycle tolerance with exact retired-instruction agreement.
Each kernel checks numerical output, CPU reads after FENCE with pre-populated
clean cache aliases, and DXA readback.

| Case (M × N × K) | Instructions (both) | SimX cycles | RTL cycles | Gap |
|---|---:|---:|---:|---:|
| GEMM (16 × 64 × 64) | 2,395 | 29,943 | 29,744 | 0.67% |
| GEMV (1 × 64 × 64) | 475 | 6,283 | 6,173 | 1.78% |
| Partial/accumulate (17 × 64 × 128) | 2,614 | 33,345 | 33,131 | 0.65% |
| Slot reuse (128 × 64 × 256) | 17,004 | 219,119 | 218,446 | 0.31% |

The XRT simulation GEMM case also passes: 1,024 output elements, zero errors,
2,395 instructions and 29,811 cycles. After restoring the local UUID header
path, its isolated rerun passed (`build_cmu/cmu-xrt-ci.log`); the parity log
retains the earlier missing-header failure for that case.

The ABI-2 command RTL/model sweep also passes for one through four clients:
60,258, 60,349, 60,444 and 60,535 cycles respectively (241,586 total).
The test catalog passes lint, and the software/simulator boundary check passes.

Run from a freshly configured build using the commands in
[PROJECT.md](../../PROJECT.md#run-the-full-system-cmu-regression). Local results
are in `build_cmu/cmu-parity-ci.log` and `build_cmu/cmu-abi2-sweep.log`.
The test catalog must put `shape: {threads: 8}` on each entry because the loader
does not inherit category-level shape defaults.

The original checks above cover one core's visibility path and multiple clients
at the standalone command boundary. Multicore coverage is described below.
The [fused MLP workload](cmu_fused.md) adds a single-launch SIMT/CMU pipeline.
Area/power and equal-MAC performance comparisons remain outstanding. XRT simulation is AFU coverage, not a physical FPGA run.

## Multicore ownership regression

`cmu_gemm -p2` and `-p4` launch one full-core workgroup on each core of one
shared-CMU socket. Each workgroup reserves all four warps to guarantee
simultaneous residency. The catalog uses one independent L1 per core and
write-back L1 caches. M must be at least the
number of peers so each CPU dirties output rows. These are deliberate test
configuration overrides, not changes to the default architecture.

Each core writes disjoint C rows and issues its own CMU FENCE before handing
the output to the CMU. All consumers then load clean aliases. After a global
barrier, the selected producer runs the existing accumulated GEMM and fences;
every consumer independently fences, reads the complete result through the CPU,
and reads the first row through DXA. A final barrier prevents early CPU reuse.
Producer ownership rotates through all cores, exercising each MMIO client and
reusing operand slots, accumulator and output storage. The reduction length
alternates between 64 and 128 in the catalog cases, so a previous round's
result cannot pass as a fresh result; the final round always uses the full K.
Host validation retains
all producer/consumer samples (4 for two cores, 16 for four), and status records
occupy separate cache lines to avoid dirty false sharing.

The catalog adds `parity-handoff-2core`, `parity-handoff-4core`, and
`afu-handoff-2core`. The parity cases retain exact instruction matching and the
existing 5% cycle tolerance. Run from a freshly configured build:

```bash
OBJCACHE= VX_XLEN=32 python -m pytest ci -m cmu -k handoff --strict-markers -v -s
```

These tests validate an explicit exclusive-ownership protocol. They do not
claim coherent concurrent CPU/CMU writes, multicore performance scaling, or
physical FPGA validation.

An exploratory one-warp-per-core run passed numerical checks and exact
instruction parity (18,380 instructions), but measured 155,726 SimX cycles
versus 166,672 RTL cycles: a 6.57% gap above the unchanged 5% limit.
Temporary phase timestamps showed differences across CPU-memory and compute
phases, not just the CMU fence. This was measured before the cache timing
correction below. The one-warp variant has not been revalidated after that
correction; the accepted catalog configuration uses four warps. The historical
log is `build_cmu/cmu-handoff-2core.log`; instrumentation was removed afterward.

### Cache timing alignment

The ownership workload exposed missing registered stages in SimX's cache
interconnect. `VX_cache_cluster` registers the shared-core arbiter and every
multi-cache memory arbiter, including the two-input case; the generic SimX
arbiter default only inserted latency above two inputs. The model now selects
those stages explicitly. Dedicated L1 data caches also retain the registered
response stage in `VX_cache_bypass`; `Cache::Config::core_rsp_delay` models that
stage for both cached and bypass responses. The instruction-cache wrapper has
no non-cacheable bypass stage and does not receive that extra delay.

No RTL timing, cache geometry defaults, or parity tolerances were changed.

### Multicore validation results

Validated December 6, 2026: all eight CMU catalog cases pass, including both
XRT simulation cases. An independent `core:parity-vecadd` check also passes:
98,320 instructions on both models, 289,600 SimX cycles versus 293,078 RTL
cycles (1.19%). The final run reports **9 passed**. The final ownership tests retain every producer/consumer
sample and vary the reduction length across handoffs.

| Case | Instructions (both) | SimX cycles | RTL cycles | Gap |
|---|---:|---:|---:|---:|
| Two-core ownership | 23,913 | 71,498 | 68,571 | 4.27% |
| Four-core ownership | 73,890 | 153,464 | 149,522 | 2.64% |

All CPU, CMU-output and DXA numerical comparisons pass. The four existing
single-core parity cases remain below 1.6%. Results and complete reproduction
commands are recorded in `build_cmu/cmu-final-validation.log`. Catalog lint,
software/simulator isolation, SimX threading-boundary checks and whitespace
validation also pass. These ownership workloads include deliberate poisoning,
fences and readbacks; their cycles are correctness-test timings, not benchmark
numbers for a CMU-versus-TCU performance claim.

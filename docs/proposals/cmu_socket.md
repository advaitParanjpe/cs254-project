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

These checks cover one core's full-system visibility path and multiple clients
at the standalone command boundary. Cross-core consumers, dirty-output-buffer
handoff, fused kernels, area/power and equal-MAC performance comparisons remain
unvalidated. XRT simulation is AFU coverage, not a physical FPGA run.

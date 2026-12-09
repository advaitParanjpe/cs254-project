# Project 8: Person B kickoff and command interface draft

Status: command-front-end prototype plus an array-facing sequencer and DXA
operand boundary. The [current implementation contract](cmu_sequencer.md)
aligns with Person A's §3.4 as of 2026-11-14. This document retains the original
ABI-1 command-front-end contract; it is not yet connected to the new sequencer.
This is not a completed cluster matrix unit or a reproduced Virgo result.

## Updated direction: follow Virgo closely

On November 13, the user relayed Person A's request to align as closely as
possible with the research paper. This supersedes the earlier preference for a
new compact array and an independently designed command interface. Use Virgo's
modified Gemmini implementation as the reference. A SystemVerilog rewrite would
be an adaptation whose behavioral and timing differences must be documented.

The [paper, Table 2 and Sections 3–5](https://arxiv.org/html/2408.12073v2)
specifies a 16×16 FP16 array, 128 KB shared memory (four banks, 8–16 subbanks),
and 32 KB accumulator memory. Its Hopper-style comparison uses four cores,
each with 64 FP16 MACs, matching the array's 256 MACs. DMA and matrix computation
overlap through double buffering. Operands reside in cluster shared memory,
accessible by cores as well as the matrix unit; a private operand SRAM is an
adaptation, not the same memory organization.

The [reference configuration](https://github.com/ucb-bar/virgo/blob/main/src/main/scala/radiance/subsystem/Configs.scala)
uses FP16 array inputs/weights, FP32 array outputs/accumulators, and weight-stationary
dataflow. Its configured scratchpad read delay is 4 and accumulator latency is 3;
these are implementation parameters, not universal end-to-end transaction times.
Pin the reference artifact/submodule revisions and inspect the full path before
adopting cycle counts. Current `main` source is not proof of the exact evaluated
artifact revision.

The following alignment constraints motivated the next component (see the
[implemented sequencer/ingress adaptation](cmu_sequencer.md)):

1. Derive the command ABI from the [reference MMIO wrapper](https://github.com/ucb-bar/virgo/blob/main/src/main/scala/radiance/tile/GemminiTile.scala)
   and matching kernels. The wrapper has command, RS1/RS2 argument, busy and
   running-operation registers. Our per-core descriptor/doorbell ABI is not a
   reproduction of that interface and must not be frozen as the final ABI.
2. Preserve independent DMA/compute progress. Revise the current globally
   serialized LOAD/COMPUTE/STORE transport before evaluating performance.
3. Make software fence semantics cover prior asynchronous work and visibility;
   the prototype's idle-only fence command is insufficient as the final API.
4. Map core and array accesses onto the agreed shared-memory ports. Record any
   DXA or separate C-writer substitution as a Vortex v3.0 adaptation.
5. Use the paper's FP16 geometry as the reference configuration, then verify
   actual v3.0 baseline MAC count/bandwidth. Do not assume four v3.0 cores already
   match four paper-baseline cores. Keep the 2-core study as a separate controlled
   experiment with an explicit equal-MAC policy.

Person A has now supplied the array/SRAM contract in `cmu_design.md` §3.4.
The new sequencer uses its block operations and event-driven completion;
its ingress protects the two DXA-filled operand slots. The original command
front end below still uses ABI 1 and needs a queued adapter before integration.

## Starting point

- Vortex tag `v3.0`, commit `7fe19369587c087f902c3e2bc2add612aa910a95`.
- Local branch: `person-b/cmu-command`.
- The user is Person B. Both people are starting from scratch; no course image,
  server, shared interface, or settled architecture was supplied.
- Actual checkpoint dates were not supplied. Week numbers below are relative
  milestones, not calendar deadlines.
- The earlier `Desktop/lab_2/vortex` checkout is v2.3 with local modifications.
  It is not the source baseline for this project.

## Ownership and order of work

| Milestone | Person B | Dependency / joint work |
|---|---|---|
| Week 6 / checkpoint 1 | Command block, C++ model, RTL, unit tests | Agree interface/timing and the two TOML configurations with A. A owns PE and tuned WGMMA baseline. |
| Week 7 | Sequencer and DXA-to-operand-SRAM boundary test | A owns array and both SRAMs; jointly run the full unit in SimX. |
| Week 8 / checkpoint 2 | Socket integration, GEMM, GEMV/skinny kernels | A owns C writer and first equal-MAC comparison; jointly merge and pass boundaries. |
| Week 9 / checkpoint 3 | Decode shapes and 2/4-core sweeps | Joint RTL/SimX trace comparison within 5%; A owns area/timing runs. |
| Week 10 / final | Sweep figures | A owns logic power and memory energy; joint report/presentation. |

Keep PE, array, SRAM and C-writer implementation with A. Shared configuration
changes belong in `VX_config.toml` and `VX_types.toml`; generated C++/RTL headers
must not be edited. The CMU additions are for joint review. ABI 1 itself is
format-agnostic; the new sequencer follows A's 16×16 FP16/FP32 datapath geometry.

## What exists now

- `hw/rtl/cmu/VX_cmu_cmd.sv`: synthesizable command front end, flat local ports.
- `sim/simx/cmu/cmu_command.{h,cpp}`: standalone edge-stepped state model intended
  for reuse by a SimX module. It is **not yet a SimObject or linked into SimX**.
- `hw/unittest/cmu_cmd`: Verilator differential harness with independent directed
  expectations and three deterministic random seeds.
- `ci/test_cmu_cmd.sh`: tests 1, 2, 3 and 4 clients from a configured build tree.
- A host unit-test catalog entry executes the sweep. Full CI has not been run.

The [new sequencer and operand ingress](cmu_sequencer.md) add block expansion,
argument checks, tagged completion, landed tracking and write protection, with
separate tests. They are not connected to ABI 1. There is still no socket MMIO
adapter, production CMU DXA route or full-system GEMM on this branch. Passing
these tests does not establish system cycle parity.

## Command-block contract: draft ABI 1

The block accepts a single already-arbitrated local MMIO stream. Each request
carries a trusted client/core index and an opaque 32-bit response ID. Core identity
must come from the interconnect, not a software-writable descriptor. A future
adapter owns arbitration, routing, alignment and global address decoding.
No global MMIO aperture has been allocated.

The stream uses valid/ready handshakes. All transfers occur on a rising edge;
sources hold valid and payload until accepted. Reset is synchronous and active
high and takes precedence over every transfer, regardless of ready signals.
Endpoints must be reset together; stale pre-reset completions must be
flushed by integration. A completion cannot be accepted on the dispatch edge.

### Local registers

Every access is an aligned 32-bit word. Writes require byte enable `0xf`.
Reads ignore byte enable. Invalid clients, unaligned addresses, unmapped accesses,
partial writes, reads of the doorbell and writes to read-only registers return
`ERR_ACCESS` without side effects. Every accepted request, including a write,
produces a response with its original ID, data (zero for writes/errors), and code.

| Offset | Access | Meaning |
|---|---|---|
| `0x000` | R | ABI version = 1 |
| `0x004` | W | Doorbell: 1=LOAD, 2=COMPUTE, 3=STORE, 4=FENCE |
| `0x008` | R | bit 0: global busy; bit 1: this client's completion record is valid |
| `0x00c` | R | This client's completion count, wrapping modulo 2^32 |
| `0x010` | R | This client's most recently completed descriptor tag |
| `0x014` | R | This client's most recent backend completion error |
| `0x100..0x13c` | RW | Sixteen 32-bit staging words, private to each client |

Word 0 is an opaque software tag, copied into the completion record. Words 1..15
are transported unchanged; their numerical/transfer meaning is deliberately
unassigned until the sequencer and datapath contract is agreed. Do not write a
production GEMM kernel against an invented layout. This is a project-local ABI,
not a binary-compatible implementation of Virgo's Gemmini command encoding.

Exactly one command can be outstanding globally. A successful LOAD/COMPUTE/STORE
doorbell atomically snapshots all words plus owner and opcode. Subsequent staging
writes cannot change that snapshot. Busy covers both waiting-for-dispatch and
waiting-for-completion. A doorbell while busy returns `ERR_BUSY` and is **not
queued**. Invalid opcodes return `ERR_OPCODE`, even when busy. Codes are 0=OK,
1=ERR_ACCESS, 2=ERR_OPCODE, 3=ERR_BUSY. Backend errors are separate opaque 32-bit
values in the completion record.

**Submission safety:** an OK response acknowledges acceptance, not execution.
Software may submit again only after a completed or rejected attempt. The future
core-MMIO adapter must expose acceptance/rejection or retain and retry BUSY
submissions; an ordinary posted store must never silently discard ERR_BUSY.
Polling busy alone is not an atomic multi-core reservation. Use one designated
issuer per core (or a software lock) so warps on the same core cannot interleave
their staging writes. Fairness among cores is the future arbiter's responsibility.

FENCE while idle records immediate completion without a backend command; while
busy it returns ERR_BUSY for retry. It orders only commands this front end has
accepted. It is not a RISC-V memory fence, a CTA barrier, a guarantee that future
commands from other cores have arrived, or a DMA/coherence fence. Backend
completion means command retirement; a STORE may still have buffered writes.
The [store retirement and visibility contract](cmu_sequencer.md#store-retirement-and-software-visibility)
requires a separate software synchronization operation before consuming C.
That operation is not implemented by ABI 1.

### Timing

- Request ready is high only when the registered response slot is empty. There
  is no same-edge response dequeue/request bypass, so peak MMIO acceptance is
  one request every two cycles with an always-ready consumer.
- A request accepted at edge E produces its response immediately after E.
  A successful non-fence doorbell also makes command valid high after E.
- Command acceptance at E+1 or later changes pending to running. Busy remains high.
- Completion acceptance at a later edge clears busy and updates the owner's tag,
  count, error and completion-valid bit. Those records persist until reset or the
  next completion; software tracks tags/counts rather than clearing status.
- Concurrent reads see pre-edge state. A submission on a completion edge receives
  ERR_BUSY and must retry next time; a status/count read sees the old value.
- Response, command and completion paths progress independently. Backpressure
  holds all output payloads stable. Completion is accepted only while running.
- Reset clears staging, response, command state and completion records. It aborts
  an outstanding command; it is not an execution-completion event.

This intentionally conservative prototype cannot overlap separate LOAD/COMPUTE/
STORE commands. Double buffering and overlap require a later dependency-aware
queue or sequencing design with matching timing-model changes. Do not use the
current serialized transport to claim final architectural performance.

## Decisions to make with Person A

| Decision | Current reference / remaining choice | Evidence needed before settling it |
|---|---|---|
| Array implementation | A's weight-stationary SystemVerilog array, a Virgo adaptation | `asplos-ae` reference; A owns arithmetic validation |
| Numeric format | Reference FP16 inputs / FP32 accumulation | Match arithmetic and rounding against the selected v3.0 baseline |
| Sharing scope | One CMU per socket; one socket per physical cluster in first experiments | Set cores and socket size consistently for 2/4-core runs; distinguish physical clusters from CTA clusters |
| Array dimensions / MAC count | 16×16 FP16 reference | Verify the exact TCU lane/block/format configuration matches 256 MACs for the reference comparison |
| SRAM sizes/layout | A's 64-KB DXA-only operand SRAM and 32-KB accumulator | Document divergence from Virgo's 128-KB core-accessible shared memory |
| Backend interface | Reference-derived MMIO and command semantics | Replace or adapt the prototype ABI explicitly |
| DMA/compute overlap | Required for faithful performance reproduction | Independent progress, buffer ownership and hazard tests |
| Fused workload | Keep one fused kernel in required scope | Assignment lists it; proposal omits it. Only remove after instructor clarification. |

The task is to reproduce mechanisms and compare fairly, not to guarantee that
the new design wins. Record unfavorable or inconclusive results as well.

## Immediate next implementation steps

Sequencing and the DXA-to-SRAM boundary now have standalone and connected tests.
See [the current handoff](cmu_sequencer.md#handoff-and-next-integration).

1. Define queued MMIO ABI 2 and connect ordered completion records to the new
   sequencer; agree the address aperture and trusted core routing. Implement
   the store visibility operation separately from retirement-count polling.
2. Add the CMU DXA destination, bank/slot metadata and fill lifecycle at the
   socket, including backpressure and last-write visibility.
3. Integrate A's SRAMs, array and C writer; wrap C++ models using SimChannel ports.
4. Complete the v3.0 toolchain/dependencies; run numerical GEMM and full-system
   SimX/RTL parity before performance sweeps.
5. Keep skinny/GEMV and the required fused workload in the kernel plan; account
   for the DXA-only operand-memory adaptation explicitly.

## Source-grounded integration notes

At the pinned revision, `hw/rtl/VX_socket.sv` instantiates `VX_dxa_core` and routes
DXA local-memory requests to per-core buses. Inspect the corresponding
`sim/simx/socket.cpp`, `sim/simx/dxa/dxa_core.cpp` and
`hw/rtl/dxa/VX_dxa_smem_wr.sv` before extending the destination path. Existing
configuration comments do not substitute for checking actual instantiated scope.

The baseline kernel exists at `tests/regression/sgemm_tcu_wg_dxa`; `sgemm_tcu`
and `sgemm_tcu_wg` also exist. `ci/testcases/dxa.yaml` has WGMMA/DXA cases, but
some independent smoke cases use different SimX and RTL settings. Do not compare
those runs as equal hardware. Choose and record one identical configuration,
precision, shape, seed, tiling, initialization and warm-up policy for both models.
Match app and simulator build flags. For equal-MAC comparisons, also record
clock, core count, TCU blocks, lanes, dot-product geometry, array MACs, SRAM
capacity/bandwidth, and any changes in memory-system resources.

Track useful MACs (`M*N*K`) separately from padded/executed MACs, and report the
denominator used for utilization. Compare system cycles over the same execution
window. Keep area/logic power and SRAM/register-file access-energy estimates
separate. No system measurements have been collected yet.

The assignment/proposal specifically call for rtlsim comparisons; keep them.
Upstream also recommends xrt for complete AFU integration coverage, which is a
separate validation level and does not replace the course's requested comparison.

## Local environment and reproduction

Native GCC 13.3, Python 3.12, GNU Make 4.3, and Verilator 5.028 run on this machine.
Yosys 0.57+157 is installed but has not been used to synthesize this block.
The existing LLVM/Vortex compiler is 18.1.7; v3.0 pins toolchain revision v3.0.1
and its release notes describe LLVM 20. Do not treat the old compiler as a
validated v3.0 kernel compiler. Third-party submodules have not been initialized.
The unit test needs only the native compiler, Python, Make and Verilator.

From the repository root, first-time setup on this machine:

```bash
mkdir -p build
cd build
../configure --xlen=32 --tooldir="$HOME/tools"
bash ci/test_cmu_cmd.sh
```

For subsequent runs, from `build/`:

```bash
../configure
bash ci/test_cmu_cmd.sh
```

The script caps build parallelism at four jobs (override `CMU_BUILD_JOBS`) and
disables the optional object cache using `OBJCACHE=` because `ccache` is absent.
It saves logs in `build/cmu-results/`. It does not modify global toolchains.

Validated on November 13, 2026, with the 32-bit configured build:

| Clients | Cycles compared | Result |
|---|---:|---|
| 1 | 60,181 | PASS |
| 2 | 60,272 | PASS |
| 3 | 60,367 | PASS |
| 4 | 60,458 | PASS |

All 241,278 cycles matched exactly, including valid/ready, response routing,
status/error data, descriptor snapshots and command state. The four-client CSV
traces were also byte-identical. Directed checks cover per-client isolation,
stalled responses/commands, rejection without side effects, completion errors,
fence behavior, simultaneous completion/submission and reset. The source-tree
software/simulator boundary check, TOML parsing and whitespace checks passed.
The 64-bit configuration and full regression suite have not been run.

To emit matching CSV traces for the current unit-test build, from `build/`:

```bash
./hw/unittest/cmu_cmd/cmu_cmd cmu-results/trace
cmp cmu-results/trace-rtl.csv cmu-results/trace-model.csv
```

For the full Vortex setup, follow `docs/install_vortex.md` and the pinned
`VERSION`, initialize recursive submodules, and download prebuilt components
into a separate project tool directory. Avoid replacing the existing `$HOME/tools`
because the older coursework depends on it. The full baseline setup remains
unfinished; no system smoke/GEMM test has been run.

## References and scope provenance

- User's workload image, read as the current ownership split:
  `ChatGPT Image Nov 13, 2026, 03_35_57 PM.jpg` (supplied separately).
- Assignment, Project 8, PDF pages 32-35:
  `cs254a_projects 2.pdf` (supplied separately).
- Project proposal, all three pages:
  `CS%20254A%20Project%20Proposal.pdf 2.pdf` (supplied separately).
- [Vortex v3.0 release](https://github.com/vortexgpgpu/vortex/releases/tag/v3.0).
- [Pinned Vortex source](https://github.com/vortexgpgpu/vortex/tree/7fe19369587c087f902c3e2bc2add612aa910a95).
- [Virgo paper](https://arxiv.org/abs/2408.12073) and
  [Virgo implementation](https://github.com/ucb-bar/virgo).

The PDFs describe the intended project, not evidence that any implementation or
measurement is already complete. The workload split takes precedence over the
proposal's older single-person wording. The prototype decisions above are our
draft choices, not instructor-approved requirements.

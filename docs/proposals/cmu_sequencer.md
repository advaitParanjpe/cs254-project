# CMU sequencer and operand boundary

Status: standalone RTL and matching C++ models, with unit and connected boundary
tests. Implemented on Person B's branch. Socket/MMIO and full SimX integration
are not implemented by these tests; no full-system GEMM or speedup is claimed.

## Reference and alignment

The implemented contract follows Person A's
[design §§3.4, 7.4 and 8.2 at `0af2fdf525`](https://github.com/advaitParanjpe/cs254-project/blob/0af2fdf52572e5b98e75b3125876fa979dfe6feb/docs/proposals/cmu_design.md),
reviewed on 2026-11-14. The combined branch includes A's array, SRAMs, C writer
and connected tests through `664182cb7`; the store-completion contract below
supersedes the original acknowledgement requirement. The shared reference is
Virgo's `asplos-ae` revision
[`4a0b1c05cd13da417875642408b8121ab8dbc624`](https://github.com/ucb-bar/virgo/tree/4a0b1c05cd13da417875642408b8121ab8dbc624).
This is a Vortex v3.0 adaptation with A's SystemVerilog array interface, not a
binary-compatible port of Gemmini's raw instruction or CISC command interface.

Shared TOML geometry matches A: 16×16 FP16 array with FP32 accumulation,
128×64×64 compute stage, four operand banks totaling 64 KB, and 32 KB of
accumulator memory. The new sequencer queue depth is four waiting commands,
in addition to one active command. `VX_CFG_DISPATCH_QUEUE_SIZE` is a different,
SIMT-core parameter: use **8 consistently across compared designs**, as A's
§8.2 recommends, when setting up experiment configurations. The upstream
core default is not changed by this component.

The C++ classes live under `sim/simx/cmu` for later reuse, but are edge-stepped
unit models, not SimObjects. Full SimX integration must use SimChannel ports.

## Compute and store sequencing

`VX_cmu_sequencer` accepts a valid/ready command containing opcode, core, opaque
software tag, slot, M, accumulator base, accumulate flag, N chunks, global
destination and destination row stride. This is an internal typed interface;
**it does not allocate MMIO registers or assign ABI-1 descriptor words**.
Only existing opcodes COMPUTE=2 and STORE=3 are accepted. LOAD/FENCE and unknown
opcodes return `ERR_OPCODE` (2). Invalid geometry/address arguments return
`ERR_ARGUMENT` (4) without issuing an operation or claiming an operand slot.

| Operation | Fields used |
|---|---|
| COMPUTE | slot 0/1, M in 1…TILE_M, accumulator row base, accumulate |
| STORE | accumulator row base, M, N chunks in 1…TILE_N/16, 64-bit destination byte address, destination row stride in bytes |
| Both | core and software tag, returned unchanged in completion |

Store destinations and row strides are 64-byte aligned. Stride must cover
all requested chunks. Bounds checks include the last accumulator row and
64-bit destination overflow. Physical-address-width, aperture permissions,
DMA descriptor validation and core identity checks belong to the socket
adapter. This prototype transports a core ID; it does not authenticate it.

COMPUTE first acquires a fully landed operand slot. The block stream then
iterates K chunks outside N chunks, N changing fastest. Let `kc=TILE_K/16`,
`nc=TILE_N/16`, and `br=SPAD_SIZE/128` (rows per bank):

| Array field | Value for `(kb, nb)` in slot `s` |
|---|---|
| A row | `2*s*br + kb` |
| A stride | `kc` rows |
| B row | `(2*s+1)*br + kb*16*nc + nb` |
| B stride | `nc` rows |
| Accumulator row | `command.acc_addr + nb` |
| Accumulator stride | `nc` rows |
| M | `command.m` |
| Accumulate | `command.accumulate || kb != 0` |

Defaults produce **16 block operations**. The sequencer offers the next block
as soon as the previous block is accepted, even when previous blocks have not
completed. The array's `block_ready` implements its `max(M,16)` initiation
interval; the sequencer does not encode that interval or a guessed 55-cycle
latency. All valid payloads hold during backpressure.

A block tag contains a 24-bit internal command generation and an 8-bit block
index. A completion bitmap accepts one `block_done_valid/tag` pulse per cycle,
including out-of-order completions. Unknown, premature and duplicate tags set
sticky `protocol_error` and do not retire work. Each accepted block must
complete exactly once, strictly after its acceptance edge. The generation
wraps modulo 2^24; integration must never retain a completion across that many
commands, and must flush all old events on reset.

One high-level command executes at a time, with multiple blocks in flight.
After all its blocks finish, the slot is released and an ordered command
completion becomes valid. The next high-level command starts after that
completion is accepted. Thus STORE waits for **all** prior COMPUTE blocks,
including when their rows overlap. STORE also prevents later compute from
overwriting an accumulator region while the C writer reads it. This is
conservative: disjoint compute/store overlap and chaining compute commands
across the final drain are not implemented. DMA into the other slot can
proceed independently throughout compute.

STORE holds its descriptor until the C writer accepts it, then waits for the
matching `store_done` tag. For a valid STORE, the writer pulses done on the
edge accepting its final output write (`req_valid && req_ready`). Ordinary
Vortex writes return no acknowledgement. At that point all output data has
left the accumulator and the sequencer may reuse its rows. Wrong/duplicate
store completions set `protocol_error`. This retirement event does not establish
memory visibility; the software synchronization requirement is defined below.

### Store retirement and software visibility

The completion contract agreed on 2026-12-03 separates these events:

| Event | Guarantee |
|---|---|
| Successful `store_done` | All output writes have been accepted at the C-writer memory port; the accumulator may be reused. |
| Sequencer completion / future `DONE_COUNT` increment | The command has retired in order. A STORE's writes may still be buffered downstream. |
| Successful software store-wait/fence | The selected stores have retired and their output is safe for the operation's documented consumers. |

Only the first two hardware events exist at this boundary. The queued MMIO
adapter, its `DONE_COUNT`, and the software visibility operation still require
socket/SimX integration. ABI-1's idle-only FENCE is not that operation. Polling
retirement counts remains useful for command progress and accumulator/operand
reuse, but alone does not authorize reading C or releasing its destination
buffer. Error completion must be distinguished from successful retirement;
the adapter must expose sequencer errors and sticky block protocol errors.

The integration must provide the following software contract:

- A wait captures a target in the issuing core's accepted command sequence.
  It covers all STOREs through that target, without waiting for unrelated
  future submissions. Counter comparisons must handle wraparound. A wait
  allowing `n` outstanding commands covers only its selected completed prefix.
- After successful synchronization, subsequent C loads by the issuing core
  and subsequent CMU DXA reads in the same socket must observe those stores.
  Other participating cores must perform the documented acquire/cache
  synchronization before consuming C; another core's polling is insufficient.
- The socket adapter must establish write ordering/drain at the relevant
  memory point and handle stale consumer cache lines. Acceptance into a
  buffered arbiter is not proof of this guarantee. A CPU `vx_fence()` alone,
  an arbitrary delay, or a read of one output line is not an established CMU
  drain protocol. RTL and SimX must implement the same mechanism.
- Software must give the CMU exclusive write ownership of the output region
  during STORE and synchronization, including resolving dirty cached aliases
  before handing it over. The acquire procedure must prevent old cached C
  values from being reused. Cross-socket and host visibility require their
  own documented runtime handoff; they are not implied by this local wait.
- Kernel completion and buffer reuse must not bypass outstanding CMU stores.
  Reset aborts unretired commands but cannot retract writes already accepted
  by memory. Recovery must quiesce that path before reusing output buffers;
  it must not report aborted work as a successful wait.

The visibility mechanism is an integration acceptance criterion, not an
implemented helper or a new register/opcode assignment. The software API must
not advertise a successful visibility wait until that mechanism is verified.

The required end-to-end regression will stall memory, issue STORE, observe
retirement while writes remain pending, synchronize, and immediately consume
C via a core load and a later DXA transfer. It must cover old C lines already
cached by each participating core, multiple output lines/banks, concurrent
traffic, back-to-back stores, errors, and reset with accepted writes pending.
Both RTL and full SimX must return the new C after successful synchronization.
The component regressions below establish acceptance semantics only.

## Operand ingress and ownership

`VX_cmu_operand_ingress` implements the 32-byte DXA-write boundary and a
slot-ownership handshake:

1. `fill_valid/ready(slot, M)` reserves a free slot for a new stage.
2. Incoming rows use a full SRAM **row address**, 256-bit data, 32-bit byte
   enables, and `last` for the final write of **each operand transfer**.
3. The accepted byte totals must be `M*TILE_K*2` for A and
   `TILE_K*TILE_N*2` for B. Only their final SRAM handshakes mark them landed.
4. `acquire_valid/ready(slot, M)` grants compute only when both are landed.
   Compute M may be smaller than, but not exceed, the loaded M.
5. Acquiring locks the slot. DXA writes to that slot are backpressured even
   when the SRAM could accept a write. The other slot remains writable.
6. `release_valid(slot)` consumes the stage and clears landed/ownership.
   Reuse requires a fresh fill reservation. Data is not erased.

All K/N chunks must be populated, including explicit zero padding for tails;
a masked-off byte is not a zero. A and B can arrive in either order, rows can
arrive out of order, and complementary byte masks are supported. Counts assume
DXA delivers every intended byte **exactly once**. They do not detect duplicate
addresses that replace missing bytes while preserving the total byte count.
That is an upstream transfer invariant, tested with an independent byte-level
SRAM scoreboard, rather than implemented with a large per-byte coverage RAM.

`last` is per A/B transfer and must reach the ingress after every other write
in that transfer. This matches the existing `VX_dxa_smem_wr` deferred-last
mechanism. Neither receipt of a global-memory response nor an enqueued SRAM
write means the slot has landed. During a valid write, `wr_ready` comes from
A's bank arbiter (reads have priority). The ingress neither owns the SRAM nor
models its internal four-cycle read latency.

Invalid addresses, empty masks, excess byte counts, early/missing final markers,
invalid fill sizes and invalid release/claim shapes set sticky `protocol_error`.
Malformed beats are consumed without forwarding a write. An affected slot is
not usable for compute; recovery currently requires a coordinated reset.
Attempts to write an unreserved, already consumed or compute-owned slot stall.
This is an internal protocol, not a software error-reporting API yet.

Reset is synchronous, active high and aborts unfinished commands rather than
completing them; accepted memory writes can still take effect.
Reset the sequencer, ingress, producer, array and writer together and discard
old completion events. A fill, acquisition, release or completion never bypasses
its registered state in the same edge. Sources must hold valid/payload until ready.

## DXA boundary harness

The operand test includes the **unmodified Vortex `VX_dxa_smem_wr` RTL**.
It delivers real 64-byte cache-line responses to that writer, including
out-of-order responses, synthetic out-of-bounds zero-fill and early-last
responses. The writer emits 32-byte writes into the ingress. An independent
byte-array SRAM checks their addresses, contents, masks and untouched bytes.
The harness also connects the real sequencer to ingress acquisition/release,
with a controllable array-completion stub.

The harness routes one bank-local DXA transfer to a selected operand bank:
`operand_row = bank*512 + writer_row`. Bank metadata remains stable until the
transfer finishes. This exercises all four banks without pretending the
existing per-core DXA address field already addresses a 64-KB CMU SRAM.
**The CMU destination flag, metadata propagation, request arbitration and
socket routing are still required.** The harness's test-only mux is not that
production integration. Its 32-byte writer configuration is explicit even
in an XLEN=64 host build; a native 64-byte DXA path will need beat splitting.

## Verification

From a configured build directory, reconfigure before running:

```bash
../configure
bash ci/test_cmu_sequencer.sh
bash ci/test_cmu_operand_ingress.sh
bash ci/test_cmu_cmd.sh
```

The sequencer sweep uses queues 2/4/8 and three valid geometries: 128×64×64,
32×32×64 and 16×16×16. It includes M=1, short/full M, accumulate/overwrite,
nonzero accumulator bases, bounds/overflow rejection, full queues, held
producers, delayed/stalled/reordered completions, wrong/duplicate tags and
reset. Independent transaction checks validate row addresses, ordering and
ownership in addition to cycle-by-cycle RTL/C++ parity.

The operand test checks partial masks, random row order, independent A/B
landing, busy-slot protection, alternate-slot progress, refills, malformed
transfers and reset. The connected case queues compute before the operands
arrive, fills the other slot while compute is active, issues all 16 blocks
before returning any completion, then completes them in reverse order.

Validated on 2026-11-14 with GCC 13.3 and Verilator 5.028:

| Test | XLEN | Cycles checked | Result |
|---|---|---:|---|
| Sequencer, three configurations | 32 and 64, each | 287,810 | PASS; exact RTL/model traces |
| Operand boundary, including connected control | 32 and 64, each | 36,223 | PASS; 26,679 SRAM writes and 643,808 enabled bytes |
| Existing command block, 1/2/3/4 clients | 32 | 241,278 | PASS |

The operand test exercises eight early-last DXA cache-line responses. The
source-layer boundary check and TOML/YAML/shell validation also pass. The
64-bit build checks these explicit port widths; it does not establish that
an unmodified XLEN=64 socket already supplies 32-byte CMU write beats.

Paired CSV traces and logs are generated under each build's `cmu-results`;
the scripts require byte-identical RTL/model traces. The operand model parity
covers the **ingress**, using observed outputs of the DXA writer as inputs;
it is not a new full-DXA SimX timing model. Full-system numerical computation
and C-writer visibility need subsequent integration tests.

The combined `cmu_cwriter` regression stalls the final write and checks that
done pulses exactly on acceptance, with no write response. It holds accepted
writes in a test sink after retirement, reuses the accumulator, and checks
that the captured data survives; reset also cannot retract an accepted write.
The `cmu_boundary` regression can defer all output writes until after ordered
command retirement, including reuse of accumulator rows by later COMPUTEs.
These test sinks model delayed visibility, not the future software wait/fence.

Revalidated on 2026-12-03 in the XLEN=32 build with Verilator 5.028:

| Test | Result |
|---|---|
| C writer | PASS: final-write stall, posted retirement, reset, and accumulator reuse; existing 183-store sweep checks 23,263 lines and 50,679 RTL/model cycles |
| Connected boundary | PASS: 3 STOREs / 142 lines held until after retirement and accumulator reuse; existing 24-tile run checks 3,014 output lines and 47,877 RTL/model cycles |
| Command / sequencer / operand ingress | PASS: all four client counts, all three sequencer geometries, and the real DXA-writer boundary |

The full-tile boundary run remains 26,832 cycles for three tiles and the
C-writer throughput remains 512 lines in 514 cycles. These are unit results.
The build required exposing `VX_find_first`'s acyclic unpacked-array tree
with Verilator `split_var` hints; no hardware logic or latency changed and
the UNOPTFLAT check remains enabled. Source-layer boundary, TOML/YAML parsing
and `git diff --check` also pass. Full-system software visibility is untested.

## Handoff and next integration

- A's branch at `664182cb7` implements the block/store valid-ready ports and
  tagged done pulses in §3.4, including the C writer and connected boundary.
  B drives slot lifecycle and the specified 32-byte SRAM write port. No fixed
  completion latency is assumed. A's eleven datapath TOML values are reused;
  only the sequencer queue depth and argument-error code are new shared values.
- The old `VX_cmu_cmd` ABI-1 prototype remains unchanged and **is not connected**
  to this sequencer. Its single-outstanding-command policy must be replaced by
  queued submission, ordered per-core completion counts and observable errors.
  Do not wire its opaque descriptor words to these ports without defining ABI 2.
- Next: queue-capable MMIO adapter and CMU DXA destination routing in
  `VX_socket`/SimX `Socket`, then A's SRAM/array and C-writer memory-port hookup.
  The software visibility operation above is part of that integration.
  Full SimX and RTL numerical GEMM/parity follow those integrations.
- The DXA-only operand memory is a documented adaptation. The required fused
  workload stays in scope: an intermediate P tile produced by cores must pass
  through global memory and DXA unless a shared-memory path is added. Charge
  that traffic and latency; A's §4.2 wording that fused kernels are "out of
  scope" does not remove the assignment requirement acknowledged in §7.4.
- A's design note at `664182cb7` reports 46.4% at 512³ for the tuned
  Hopper-style baseline. Its B-row prefetch is implemented in RTL and SimX;
  §8.2 records a one-core depth-2 parity gap of −2.9%. Those are A's reported
  baseline results, not a full-system CMU measurement. Virgo Table 3's
  60.5/72.8/77.0% are paper Hopper-style utilization for 256³/512³/1024³,
  not our current results or mandatory thresholds.

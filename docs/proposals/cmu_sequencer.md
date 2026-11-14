# CMU sequencer and operand boundary

Status: standalone RTL and matching C++ models, with unit and connected boundary
tests. Implemented on Person B's branch. Socket/MMIO and full SimX integration
are not implemented by these tests; no full-system GEMM or speedup is claimed.

## Reference and alignment

The implemented contract follows Person A's
[design §§3.4, 7.4 and 8.2 at `0af2fdf525`](https://github.com/advaitParanjpe/cs254-project/blob/0af2fdf52572e5b98e75b3125876fa979dfe6feb/docs/proposals/cmu_design.md),
reviewed on 2026-11-14. The shared reference is Virgo's `asplos-ae` revision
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
matching `store_done` tag. The writer must assert done only after its last
global write is acknowledged with the required visibility, as A's contract
states. Request acceptance alone is not a store completion. Wrong/duplicate
store completions set `protocol_error`.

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

Reset is synchronous, active high and cancels work rather than completing it.
Reset the sequencer, ingress, producer, array and writer together and discard
old events. A fill, acquisition, release or completion never bypasses its
registered state in the same edge. Sources must hold valid/payload until ready.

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
it is not a new full-DXA SimX timing model. Numerical array computation and
C-writer visibility need A's implementations and subsequent integration tests.

## Handoff and next integration

- A implements the block/store valid-ready ports and tagged done pulses in §3.4.
  B drives slot lifecycle and the specified 32-byte SRAM write port. No fixed
  completion latency is assumed. A's eleven datapath TOML values are reused;
  only the sequencer queue depth and argument-error code are new shared values.
- The old `VX_cmu_cmd` ABI-1 prototype remains unchanged and **is not connected**
  to this sequencer. Its single-outstanding-command policy must be replaced by
  queued submission, ordered per-core completion counts and observable errors.
  Do not wire its opaque descriptor words to these ports without defining ABI 2.
- Next: queue-capable MMIO adapter and CMU DXA destination routing in
  `VX_socket`/SimX `Socket`, then A's SRAM/array and C-writer memory-port hookup.
  Full SimX and RTL numerical GEMM/parity follow those integrations.
- The DXA-only operand memory is a documented adaptation. The required fused
  workload stays in scope: an intermediate P tile produced by cores must pass
  through global memory and DXA unless a shared-memory path is added. Charge
  that traffic and latency; A's §4.2 wording that fused kernels are "out of
  scope" does not remove the assignment requirement acknowledged in §7.4.
- A's baseline tuning continues independently. At the reviewed revision,
  §8.2 reports 40.6% at 512³ in SimX, with B-row prefetch not yet implemented in
  RTL. Virgo Table 3's 60.5/72.8/77.0% are Hopper-style utilization for
  256³/512³/1024³, not our current results or mandatory thresholds. Keep the
  model-only prefetch out of any claim of matched RTL/SimX baseline parity
  until its RTL implementation is tested.

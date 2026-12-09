# Cluster Matrix Unit (CMU): Virgo on Vortex — Design

**Scope:** CS254A Project 8. A matrix unit shared by the cores of one socket,
fed from its own operand SRAM by DXA, accumulating into its own SRAM, and
compared against the per-core WGMMA tensor core at equal MAC count. This note
fixes the design for Phase 2 and records the Phase 1 baselines. Status: draft;
open items are in §7.4. Base: Vortex tag `v3.0` (`7fe193695`).

Ownership: Person A holds the cells, array, operand and accumulator SRAMs, C
writer, tuned baseline kernel, and area, timing and power. Person B holds the
command interface, sequencer, socket and SimX integration, and the kernels,
including the fused kernel; see [cmu_person_b.md](cmu_person_b.md).

Reference: Kim et al., *Virgo: Cluster-level Matrix Unit Integration in GPUs
for Scalability and Energy Efficiency*, ASPLOS 2025 (arXiv:2408.12073).
Reference RTL: github.com/ucb-bar/virgo at tag `asplos-ae` (commit
`4a0b1c05cd`, the artifact-evaluation version, archived as Zenodo record
14835069). Array settings below come from its
`radiance/subsystem/Configs.scala` (`WithRadianceGemmini`).

---

## 1. Virgo in brief

Virgo moves the matrix unit out of the SIMT core. One weight-stationary
Gemmini 16×16 FP16 systolic array per cluster reads A and B from the cluster's
shared memory
(128 KB, banked, reached over a cluster network), accumulates into a 32 KB
SRAM of its own, and takes commands through memory-mapped registers. A DMA
engine in the cluster moves tiles between global and shared memory, and also
writes the accumulator memory out to global memory. One operation covers a
128×64×128 tile, which sets the thread-block tile; a thread block spans the
cluster's cores and shares one copy of each operand tile in shared memory.

Software model: one warp issues matrix commands without stalling; producer
warps or the DMA stage the next K tile into a double-buffered shared memory;
`virgo_fence(n)` blocks a warp until all but its `n` most recent asynchronous
operations finish, and a cluster barrier aligns cores each iteration. Polling
for completion cost about 2.4% of runtime on FlashAttention-3.

All designs compared hold 256 FP16 MACs per cluster:

| design | matrix units | operands from | accumulators in |
|---|---|---|---|
| Volta-style | 8 cores × 32 MACs | register file | register file |
| Ampere-style | 8 cores × 32 MACs, plus DMA into shared memory | register file | register file |
| Hopper-style | 4 cores × 64 MACs | shared memory | register file |
| Virgo | 1 × 256 MACs (16×16) | shared memory | 32 KB accumulator SRAM |

Shared by all designs (paper, Table 2): 1 cluster; 8 warps × 8 lanes per core;
8 KB integer + 8 KB FP registers per core; 128 KB shared memory per cluster;
16 KB L1I and 16 KB L1D per core; 512 KB L2. MAC cells are fully pipelined
HardFloat units.

MAC utilization (paper, Table 3):

| design | 256³ | 512³ | 1K³ |
|---|---|---|---|
| Volta-style | 25.6% | 30.3% | 30.3% |
| Ampere-style | 37.5% | 45.6% | 52.3% |
| Hopper-style | 60.5% | 72.8% | 77.0% |
| Virgo | 66.1% | 77.9% | 86.5% |

Against the Hopper-style design Virgo cuts active power 24.2% and GEMM energy
32.5% (80.3% against Ampere-style), at 3.0% more SoC area (and 0.1% less than
Volta-style). The paper attributes the savings to the SIMT core rather than
the matrix unit: 8% of the Hopper-style design's retired instructions,
accumulators in a single-banked SRAM instead of the multi-banked register
file, and 41% less shared-memory energy from better reuse (2.25 MiB of
shared-memory reads for a 256³ GEMM against 4 MiB). Evaluation: RTL simulation
plus Genus/Joules at 400 MHz in a commercial 16 nm process, reporting *active*
power (total minus idle, because the synthesized Vortex core's idle power is
high).

**Target to reproduce on Vortex:** the Hopper-style vs. Virgo row pair —
higher MAC utilization as GEMMs grow, with fewer retired instructions,
register-file accesses and shared-memory reads per MAC.

---

## 2. Mapping onto Vortex v3.0

| Virgo baseline | Vortex v3.0 equivalent |
|---|---|
| Volta-style | `sgemm2_tcu`: WMMA, tiles staged through shared memory into registers; tile 8×8×16, 32 MACs per unit, as in the paper |
| Hopper-style | `sgemm_tcu_wg_dxa` with `-DWGMMA_SS`: WGMMA reading A and B from shared memory through tile buffers, a 16×16 fp32 accumulator tile in registers per warpgroup, DXA staging with async barriers |
| Ampere-style | no tensor-core test today (`sgemm2_dxa` is scalar); not required |

What v3.0 already has: a per-core tensor unit (`hw/rtl/tcu/`), a DXA engine per
socket that writes only into per-core shared memory, cross-core barriers
(`vortex::gbarrier`), and an uncached IO window. What it lacks for Virgo: a
memory shared by several cores, a path from DXA to anything but a core's
shared memory, and register-file and kernel-instruction counters (added in
Phase 1, §6).

"Cluster" in Virgo maps to a Vortex **socket**: the level that already shares
L1 caches and one DXA engine among `VX_CFG_SOCKET_SIZE` cores. A Vortex
`VX_cluster` is the level above and holds the L2.

---

## 3. Design

| element | choice |
|---|---|
| placement | one unit per socket, in `VX_socket.sv` and SimX `Socket` |
| compute | 16×16 weight-stationary systolic array (256 MACs), as in Virgo's Gemmini configuration; HardFloat cells (§7.1). Each cell holds one B value; rows of A stream across and partial sums flow down the columns into the accumulator SRAM. Each cell has two weight registers, so the next 16×16 block of B preloads while the current one streams |
| format | fp16 in, fp32 accumulate (the v3.0 default) |
| tile | 128×64 output, K = 64 per stage |
| operand SRAM | 64 KB, filled only by DXA; two stages of {A 128×64, B 64×64} fp16 = 48 KB; rows 32 B wide to match a DXA write beat at NT=8 |
| accumulator SRAM | 32 KB fp32 = one 128×64 C tile, as in Virgo; takes one 16-wide row of partial sums per cycle and adds it in, or overwrites on a tile's first K pass |
| latencies | operand-SRAM read 4 cycles, accumulator 3 cycles, one register between cells and one at the array output, as in Virgo (`spad_read_delay`, `acc_latency`, `tile_latency = 0`, `mesh_output_delay = 1`); build parameters (§3.4) |
| per-core shared memory | 16 KB (Vortex's minimum), since the unit holds the operands |
| commands | memory-mapped registers in the IO window (§3.1) |
| operand loads | DXA with a destination flag; flagged writes route to the operand SRAM; the unit marks each slot "landed" on its last write |
| C write-back | the unit writes the accumulator tile to global memory as one more client of the socket's memory arbiter |

### 3.1 Command registers (draft)

The command interface is Person B's ([cmu_person_b.md](cmu_person_b.md)); this
draft records what the array and SRAMs need from it, not the final ABI.

The IO window already bypasses the L1 cache. Requests to this range are
peeled off the socket's L2-bound port by a small filter, modeled on the OM
aperture steer in `VX_graphics.sv`. Each core gets its own 64-byte window so
cores never race on argument registers.

| offset (from `0xF000 + 0x40 × core_local_id`) | register | access |
|---|---|---|
| `0x00` | `STATUS`: bit 0 busy, bits 15:8 queued commands | R |
| `0x04` | `DONE_COUNT`: commands retired from this window | R |
| `0x08`–`0x14` | `ARG0`–`ARG3` | W |
| `0x18` | `DOORBELL`: opcode; enqueues the command with ARG0–3 | W |

| opcode | arguments |
|---|---|
| `COMPUTE` | A slot, B slot, accumulator region, tile dims, accumulate flag (0: the first K pass overwrites the region, as `virgo_compute(..., accum)` does); waits for both slots' landed bits |
| `STORE_C` | accumulator region, global address, row stride |

`DONE_COUNT` tracks command retirement: wait until it reaches the number of
commands issued minus `n`, with wraparound-safe comparisons. For STORE_C this
alone does not guarantee output visibility. The software store-wait/fence
must also provide the ordering and cache synchronization in the
[completion contract](cmu_sequencer.md#store-retirement-and-software-visibility).
That visibility operation and this MMIO adapter are not yet implemented.
`0xF000` sits above the console buffer
and exit code (which end near `0x8350`) and below `VX_MEM_USER_BASE_ADDR`.

### 3.2 Kernel flow (leader warp per socket)

```
DXA A[k0], B[k0] -> slot 0
for each K tile k:
    if k+1 exists: DXA A[k+1], B[k+1] -> slot 1-s
    COMPUTE(slot s, accumulate = k > 0) ; unit waits until slot s has landed
    poll DONE_COUNT until COMPUTE(k-1) retired   ; slot 1-s free for k+2
    s = 1 - s
STORE_C ; wait for retirement and synchronize output visibility
```

Ordering between the command stores (LSU path) and DXA issue (SFU path) is not
implied by the hardware; the kernel fences between them.

Sanity check at 256 MACs: a 128×64×64 K step is 2048 compute cycles, while
DXA moves its 24 KB in 768 beats of 32 B, so one DXA engine keeps up.

### 3.3 Cell (implemented, week 6)

`hw/rtl/cmu/VX_cmu_pe.sv` (with `VX_cmu_fma.sv`), C++ model
`sim/simx/cmu/cmu_pe.{h,cpp}`, test `hw/unittest/cmu_pe`. It copies Gemmini's
PE in weight-stationary mode together with the mesh register in front of it,
using Virgo's settings (`tile_latency = 0`: one register between cells, the
multiply-add itself combinational):

| port | flows | meaning |
|---|---|---|
| `a` (fp16) | left to right, every cycle | one element of a row of A |
| `b` (fp32) | top to bottom | partial sum; `out_b = a × w_active + b` |
| `d` (fp16) | top to bottom | next weight, shifted through the inactive weight register (one row per two cycles) |
| `prop` | top to bottom | picks the active weight register; a flip reaches row r one cycle after row r−1 |
| `valid` | top to bottom, every cycle | `b`, `d`, `prop` and the weights only move on valid cycles |

Arithmetic is Gemmini's `FloatArithmetic.mac`: both fp16 operands widened to
fp32 (exact), one fused multiply-add, round-to-nearest-even, RISC-V canonical
NaN. Built from HardFloat's pre- and post-multiply stages around a plain
multiply-add (the bsg wrapper in `third_party` needs BaseJump modules this
tree does not have); no exception flags, as in Gemmini. The weight that becomes
active on a flip is the one on `d` in the cycle before the flip, so a column's
weights enter bottom row first over the 16 cycles before its flip.

The test checks, bit for bit: the model against an independent reference
(exact fp16 decode + C `fmaf`) on 52.8 M triples, every fp16 activation
against 25 special weights and 20 special partial sums plus random triples
biased toward cancellation and subnormals; the RTL against the model on every
output every cycle for 14.8 M cycles, including 11.8 M arithmetic triples; and
the weight/propagate/valid timing above, from the spec rather than the model.
Planting a wrong rounding mode or a wrong weight register makes it fail.

### 3.4 Datapath interface (implemented, weeks 7–8)

What the sequencer drives and what the array, SRAMs and C writer promise
back. Same conventions as `VX_cmu_cmd`: valid/ready, rising edge, synchronous
active-high reset. Sizes are the `[cmu]` defaults in `VX_config.toml`; the
layout scales with them.

**Operand SRAM.** 64 KB as 4 single-ported banks of 512 rows × 32 B; a row
is 16 fp16. Row address is 11 bits, bank = `addr[10:9]`. Default layout, both
row-major as DXA writes them:

| bank | holds | row of element chunk |
|---|---|---|
| 0 / 2 | A of slot 0 / 1, 128 × 64 fp16 (16 KB) | A[m, 16j…16j+15] at `m·4 + j` |
| 1 / 3 | B of slot 0 / 1, 64 × 64 fp16 (8 KB, upper half spare) | B[k, 16j…16j+15] at `k·4 + j` |

The array reads only the slot it is computing on, so DXA filling the other
slot never meets it in a bank. Write port (DXA side, Person B):
`wr_valid, wr_ready, wr_addr[10:0], wr_data[255:0], wr_byteen[31:0]`;
`wr_ready` drops only if the array reads that bank in the same cycle (reads
win). Keeping DXA out of a slot under compute stays with the sequencer and
kernel (§7.4). Read latency 4 cycles, fully pipelined (internal).

**Block op** (sequencer → array). One 16×16 block of B against M rows of A,
added into M rows of 16 accumulators. A `COMPUTE` on slot s with tile rows M
becomes `(TILE_K/16) × (TILE_N/16)` = 16 block ops, for k-chunk `kb` and
n-chunk `nb`:

| field | value for (kb, nb) | meaning |
|---|---|---|
| `a_addr` | A base of slot s + `kb` | row of A[0, kb chunk] |
| `a_stride` | 4 | rows from A[m] to A[m+1] |
| `m` | 1 … 128 | rows of A to stream |
| `b_addr` | B base of slot s + `kb·16·4 + nb` | row of B[16·kb, nb chunk] |
| `b_stride` | 4 | rows from B[k] to B[k+1] |
| `acc_addr` | region base + `nb` | accumulator row of C[0, nb chunk] |
| `acc_stride` | 4 | rows from C[m] to C[m+1] |
| `accumulate` | `COMPUTE.accumulate` or `kb > 0` | 0 overwrites (first K pass), 1 adds |
| `tag` | any | returned on `done` |

K and N chunks are always full; a partial tile is zero-padded by the kernel.
M can be anything from 1 to 128.

Timing: the array takes a block op every `max(m, 16)` cycles. Sixteen cycles
is the weight preload, which overlaps the previous op's stream of A, so a full
`COMPUTE` (16 ops × 128 rows) issues in 2,048 cycles. For an op accepted at
cycle t (measured in the week-7 RTL): B rows are read at t+1 … t+16, row 15
first; A rows from t+17; the first A row enters the array with the weight flip
at t+21; the first C row is written at t+55 and the last at t+54+m, when
`done` (with `tag`) pulses. Nothing stalls inside, so this holds for every op;
the sequencer still waits for `done` rather than counting cycles.

**Accumulator SRAM.** 32 KB as one bank of 512 rows × 64 B; a row is 16 fp32,
C[m, 16j…16j+15] of the tile at `m·4 + j`. The array writes one row per
cycle: overwrite, or read-add-write with fp32 add, round-to-nearest-even,
3 cycles, no forwarding (as in Gemmini). In the block-op flow two ops touching
the same row are at least 16 cycles apart, because each needs its own weight
preload; an add to a row still in flight would read stale data, so it sets the
sticky `protocol_error` instead. Read port for the C writer:
`acc_rd_valid, acc_rd_ready, acc_rd_row[8:0]`, `acc_rd_data[511:0]` the next
cycle; `acc_rd_ready` drops in a cycle where an array row accumulates (one
read port).

**Store op** (sequencer → C writer). Writes part of the accumulator to global
memory:

| field | meaning |
|---|---|
| `acc_addr`, `acc_stride` | first accumulator row, rows between C rows (4) |
| `m`, `n_chunks` | C rows (1 … 128) and 16-wide chunks per row (1 … 4) |
| `dst_addr`, `dst_stride` | global byte address of C[0, 0], bytes between C rows |
| `tag` | returned on `done` |

The C writer issues one 64 B line write per accumulator row through one
memory port on the socket's arbiter (Person B's integration), rows in order and
chunks in order within a row, up to one per cycle as the port accepts them.
Vortex caches do not answer writes, so `done` pulses in the cycle the last
write is **accepted** by the port. The accumulator can then be reused, but
downstream writes may still be buffered. Software consumption requires the
[store visibility operation](cmu_sequencer.md#store-retirement-and-software-visibility);
neither port acceptance nor a retirement counter promises global visibility.
There is no per-write acknowledgement to wait for. Port:
`VX_mem_bus_if` master, 64-byte lines, `rw = 1`, full byte enable, attribute
and tag zero. The sequencer starts a store only after `done` from every block
op that writes those rows.

**Person B provides:** DXA writes onto the operand-SRAM write port and the
"landed" tracking per slot; expanding `COMPUTE` into block ops and `STORE_C`
into a store op; ordering stores after their block ops; and the memory port
for the C writer.

### 3.5 Array, SRAMs, block executor and C writer (implemented, weeks 7–8)

| part | RTL (`hw/rtl/cmu/`) | model (`sim/simx/cmu/`) | test (`hw/unittest/`) |
|---|---|---|---|
| 16×16 WS array | `VX_cmu_array.sv` | `cmu_array.{h,cpp}` | `cmu_array` |
| operand SRAM, 4 banks, read delay 4 | `VX_cmu_spad.sv` | in `cmu_datapath` | `cmu_datapath` |
| accumulator SRAM + fp32 add | `VX_cmu_acc.sv`, `VX_cmu_fadd.sv` | in `cmu_datapath` | `cmu_datapath` |
| block executor + all of the above | `VX_cmu_datapath.sv` | `cmu_datapath.{h,cpp}` | `cmu_datapath` |
| C writer (accumulator → memory) | `VX_cmu_cwriter.sv` | `cmu_cwriter.{h,cpp}` | `cmu_cwriter` |

- `cmu_array`: random blocks, M = 1 … 128, back to back or with gaps; RTL =
  model every cycle, each output row = a reference fma chain at latency 32.
- `cmu_datapath`: COMPUTE-shaped streams of 16 block ops (M = 1 … 128,
  overwrite or accumulate) while the other slot is written in random order,
  some rows as two partial-byte-enable writes; rewrites into the slot under
  compute (write stalls) and C-writer reads during compute (read stalls).
  RTL = model every cycle; at the end every written accumulator row = an
  independent reference (fma chain per column, then fp32 add); done tags in
  order, each exactly 54 + m cycles after acceptance.
- `cmu_cwriter`: random store ops (M, chunks, strides, addresses) with
  random accumulator-port and memory stalls; RTL = model every cycle; every
  line write's address, order and data against the store-op definition; done
  in the cycle the last write is accepted, including a stalled final beat.
  Accepted writes may remain in the test sink after retirement and accumulator
  reuse; reset does not retract them. A full 128 × 64 tile (512 lines)
  takes 514 cycles. A malformed op completes without writing and sets
  `protocol_error`.
- `cmu_boundary` (joint with Person B): `VX_cmu_operand_ingress` and
  `VX_cmu_sequencer` driving `VX_cmu_datapath` and `VX_cmu_cwriter`, one C
  tile at a time from DXA rows to memory: one to three COMPUTEs (overwrite,
  then accumulate) and a STORE of 1–4 chunks per tile. Double-buffered fills,
  DXA rows in random order (some as complementary byte masks), random stalls.
  No protocol error in any block, completions in order, datapath and C writer
  = their models every cycle, memory and accumulator = the reference.
- Measured there, full tiles (M = 128, K = 256, N = 64, operands landed
  early): 3 tiles in 26,832 cycles for 24,576 cycles of array work, **91%**.
  The rest: the array idles 59 cycles between COMPUTEs, because the
  sequencer waits for all of a command's done tags before starting the next
  (54 + m latency, then the completion handshake), and each tile's 514-cycle
  STORE runs alone. The datapath accepts ops from the next command back to
  back, so overlapping commands in the sequencer would remove the first; the
  second needs the next tile's first COMPUTE to start while the C writer
  drains (it overwrites the rows being stored) — a second accumulator region
  or row-level ordering (§7.4).
- `cmu_gemm`: a whole GEMM (M, N, K multiples of 128, 64, 64) through the
  `cmu_boundary` top, fed by a model of the socket's DXA engine, with C in
  memory checked against a reference in the array's order. It gives the unit's
  cycle counts until the SimX integration exists (§8.5). Default run: 256³.

---

## 4. Configurations

All designs: 1 cluster, NT=8, NW=8, `ISSUE_WIDTH=1` (single-issue, one ALU and
one FPU block per core), one 16 KB L1I and L1D per core
(`NUM_ICACHES`/`NUM_DCACHES` = cores per socket), 512 KB L2, fp16 in / fp32 out,
`DISPATCH_QUEUE_SIZE=8` (agreed with Person B; the default 4 caps the
Hopper-style tensor unit near 30%, §8.2).

Every design runs at one clock, 400 MHz, Virgo's clock (decided
2026-12-08). The unit's cell does a whole FMA in one cycle; the unit closes
at 406 MHz when ABC runs `&dch` on the combinational logic
(`ABC_COMB_DCH=1` in `hw/syn/yosys/run_synth.sh`, no RTL change,
[cmu_physical.md](cmu_physical.md)). The baseline tensor units close at
739–771 MHz (§8.6). Time is cycles ÷ 400 MHz, so cycle ratios are time
ratios. SimX's HBM2 model (`HBM2_2Gbps`, 1 GHz) runs on its own clock
against the 400 MHz core: `-DMEM_CLOCK_RATIO=0.4` in every design's
`CONFIGS` (`ci/cmu_gemm_eval/run_all.sh` sets it from `P8_MHZ=400`).
§8.1–8.4 used SimX's default of 1, which ticks HBM2 once per core cycle.
An earlier version of §8 ran everything at 375 MHz with
`MEM_CLOCK_RATIO=0.375`, the unit's Fmax without `&dch`; its results are
kept in `docs/results/cmu_gemm_eval` under the `m0.375` and `f375` names.

| design | cores | tensor hardware | MACs | shared memory | Vortex settings |
|---|---|---|---|---|---|
| Volta-style | 8 | 1 WMMA block per core | 8 × 32 = 256 | 16 KB per core | `NUM_CORES=8 SOCKET_SIZE=4 LMEM_LOG_SIZE=14`, `sgemm2_tcu` |
| Hopper-style | 4 | 1 WGMMA block per core with the 2·TC_K dot product | 4 × 64 = 256 | 32 KB per core | `NUM_CORES=4 SOCKET_SIZE=4 LMEM_LOG_SIZE=15 TCU_FEDP2K TCU_BPREFETCH_ENABLE TCU_BPREFETCH_DEPTH=2`, DXA, `sgemm_tcu_wg_tuned -DWGMMA_SS -DWGMMA_NRC=32` (§8.2) |
| Cluster unit | 4 | per-core TCU off; one unit per socket | 256 | 16 KB per core | `NUM_CORES=4 SOCKET_SIZE=4 LMEM_LOG_SIZE=14`, DXA |

Tensor:SIMT ratios match the paper: 32:8 = 4:1 for Volta-style and 64:8 = 8:1
for Hopper-style.

### 4.1 Total SRAM

L1, L2 and register files are identical between the Hopper-style design and
the unit. Reported side by side:

| design | per-core shared memory | operand SRAM | accumulator SRAM | total |
|---|---|---|---|---|
| Volta-style | 8 × 16 = 128 KB | — | — | 128 KB |
| Hopper-style | 4 × 32 = 128 KB | — | — | 128 KB |
| Cluster unit | 4 × 16 = 64 KB | 64 KB | 32 KB | 160 KB |
| Virgo (paper) | 128 KB, cluster-shared | — | 32 KB | 160 KB |

The unit adds the same 32 KB over its baseline that Virgo adds over its own.

### 4.2 Known differences from the paper

| # | paper | here | effect |
|---|---|---|---|
| 1 | one 64-MAC unit per core | one WGMMA block widened with `TCU_FEDP2K` | same peak; dense WGMMA only |
| 2 | 128 KB shared memory per cluster, usable by one thread block | 4 private 32 KB pools; a thread block lives on one core | the baseline's thread-block tiles are capped at 32 KB of operands; Virgo's 128×64×128 tile double-buffered needs 96 KB |
| 3 | a thread block spans the cluster and shares one copy of each tile | each core DXAs its own copy of any tile it shares with another core | DXA and L2 traffic are multiplied by the cores sharing a tile — and DXA is the measured bottleneck (§8) |
| 4 | the unit reads the shared memory the cores also use | the operand SRAM is DXA-only | cores cannot write operands for the unit directly: a fused kernel's intermediate tile (FlashAttention-3's P) goes core → global memory → DXA, and that traffic and latency are charged to the unit; the fused kernel stays in scope (§7.4). GEMM is unaffected |
| 5 | K = 128 per operation | K = 64 per stage | keeps the unit's added SRAM equal to Virgo's (§4.1) |
| 6 | Hopper-style unit is driven by an internal state machine | each WGMMA micro-op passes through the core's issue and operand stages | the baseline spends more issue energy per MAC than the paper's |
| 7 | retired instructions count each instruction once | SimX retires every micro-op | the kernel-instruction counter (§6) restores the paper's metric |
| 8 | Hopper's TMA writes swizzled shared-memory layouts at full rate | DXA's block-major mode writes one 2-byte element per cycle, so the tuned baseline reads A and B pre-packed by the host into block-major stage tiles that DXA copies whole | the baseline gets its preferred layout for free; the unit reads plain row-major A and B |

---

## 5. Measurement

| quantity | source |
|---|---|
| cycles | MPM core class |
| time | cycles ÷ 400 MHz, the common clock (§4) |
| MAC utilization | M·N·K ÷ (cycles × peak MACs per cycle of the design, §4) |
| retired instructions, paper's sense | `KERNEL_INSTRS`, §6 |
| tensor micro-ops | `INSTR_TCU` (counts micro-ops) |
| register file reads and writes | `GPR_READS/WRITES`, §6 |
| shared-memory read footprint (paper Table 4) | tile-buffer reads (`TCU_LMEM_READS`) × 32 B; the unit's own operand-SRAM reads |
| shared-memory traffic | MEM class `LMEM_READS/WRITES` (all bank requests, DMA included), DXA `LMEM_WRITES` |
| global traffic | MEM and L2 classes |
| area, timing | Yosys/OpenSTA, ASAP7, every target at 400 MHz (§8.6) |
| energy | active energy: Σ accesses × energy per access (register file, shared memory, operand and accumulator SRAM, from one source such as CACTI) + OpenSTA logic power at 400 MHz with rtlsim SAIF, minus idle |

The open-source flow blackboxes every SRAM, including the GPR banks, so it
reports SRAM area only as a per-bit estimate and no SRAM power; the per-access
model covers that gap and is reported as an estimate.

---

## 6. Phase 1 changes

Register file traffic is counted in SimX in warp-wide register accesses (one
GPR bank row at `SIMD_WIDTH == NUM_THREADS`): reads per micro-op in the
operand collector, excluding `x0`; writes once per committed instruction with
a destination. Kernel instructions count each macro instruction once: the
micro-op sequencer clears a flag on every micro-op but the last. All are
exposed in the TCU MPM class; the RTL returns 0.

| CSR | counter |
|---|---|
| `0xB06` `VX_CSR_MPM_TCU_GPR_READS` | reads by tensor micro-ops |
| `0xB07` `VX_CSR_MPM_TCU_GPR_WRITES` | writes by tensor micro-ops |
| `0xB08` `VX_CSR_MPM_GPR_READS` | reads, all instructions |
| `0xB09` `VX_CSR_MPM_GPR_WRITES` | writes, all instructions |
| `0xB0A` `VX_CSR_MPM_KERNEL_INSTRS` | retired instructions, each macro-op counted once |

Files: `VX_types.toml`, `sim/simx/{opc_unit,operands,core,csr_unit,sequencer,instr_trace}.*`,
`sw/runtime/common/perf.cpp`.

---

## 7. Decisions

### 7.1 Compute structure — decided

**Main design:** a 16×16 weight-stationary systolic array, fp16 inputs with
fp32 accumulate, cells built from HardFloat primitives (`third_party/hardfloat`,
already wrapped by the tensor unit's BHF backend in `hw/rtl/tcu/bhf`; the
paper's units are HardFloat too). **Fallback:** the TFR dot-product grid
below, if the array is behind at Checkpoint 2. **Optional extension:** both
behind the same command interface.

Weight-stationary because Virgo is: the pinned `Configs.scala` sets
`dataflow = Dataflow.WS`, and §5.2 of the paper places accumulation in the
accumulator memory, which is Gemmini's weight-stationary mode (output-stationary
accumulates in the cells). Changed from output-stationary on 2026-11-13.

The grid's shape and dataflow, not the choice of systolic vs. not, set how many operand
bytes the unit reads from its SRAM per MAC. That bandwidth drives the
shared-memory energy Virgo saves, so it must stay near Virgo's.

| 256-MAC structure | operands read per cycle | B/MAC | accumulators held |
|---|---|---|---|
| per-core TCU block (reference, 32 MACs) | 48 B | 1.5 | in registers |
| 4×4 grid, 16-wide dot products | 256 B | 1.0 | 16 |
| 8×8 grid, 4-wide dot products | 128 B | 0.5 | 64 |
| 16×8 grid, 2-wide dot products (TFR FEDP, 1 word) | 96 B | 0.375 | 128 |
| 16×16 array, output-stationary | 64 B | 0.25 | 256 in the array |
| 16×16 array, weight-stationary (Virgo / Gemmini; chosen) | 32 B of A, plus 512 B of B per 128-row stream ≈ 36 B | 0.14 | none in the array; 16 partial sums per cycle go to the accumulator SRAM |

The 16×8 grid reuses the tensor unit's TFR dot product, so rounding matches
the baseline, but reads 2.7× the operand bytes per MAC of the weight-stationary
array. Its 4-cycle latency means four output sub-tiles must be interleaved, as
the per-core unit does across M and N steps. The weight-stationary array reads
the fewest operand bytes but does one accumulator-SRAM read-add-write per 16
MACs (each output gets one add per 16-deep column pass), against one per
output per K stage (per 64 MACs) for output-stationary; the energy model
charges it. Each cell rounds its own add, so the CPU-reference check needs a
looser tolerance than the TFR path.

### 7.2 Baseline kernel — decided

Phase 2 adds a tuned Hopper-style WGMMA kernel (SS mode, larger K per DXA
stage with several WGMMAs per barrier, larger tiles within the 32 KB
per-core limit). The stock test kernels are correctness tests and reach
4–20% MAC utilization (§8), far below the 60–77% Virgo reports for its tuned
Hopper-style baseline; comparing against them would overstate the unit's
advantage. Timebox: about 3 days or 50% MAC utilization at 512³ on 4 cores,
whichever comes first; the result is reported either way.

Outcome (2026-11-14): 46.4% at 512³ and 49.3% at 1K³ with SimX's default
memory timing (48.5% and 56.9% with the comparison's, §4 and §8), with two baseline
hardware changes the kernel alone could not avoid: dispatch queue 8 for every
design and a 2-row B prefetch in the tensor unit's tile buffer (§8.2). The
rest of the gap to the paper is a per-WGMMA start-up through the tensor unit's
single shared-memory port; the baseline is frozen there.

### 7.3 Unit parameters — decided

K = 64 per stage, a 64 KB DXA-only operand SRAM, a 32 KB accumulator SRAM, and
16 KB of shared memory per core in the unit configuration (§3, §4.1).

K = 64 costs little with the weight-stationary array. A stage is 16 blocks of
B (4 along K × 4 along N), each streaming the tile's 128 rows of A: 2,048 busy
cycles. The next block's weights preload into each cell's second weight
register during the current stream, so blocks run back to back. The first
preload, the fill and drain skew and the SRAM and accumulator latencies
(about 55 cycles, §3.4) are paid once per `COMPUTE`, under 3% at K = 64, and
less when commands chain. Accumulator traffic is one read-add-write per 16
MACs whatever K is.

Short M (decode-shaped GEMMs): a weight preload takes 16 cycles and hides
only behind at least 16 rows of A, so below that the array is at most M/16
busy. The same 16 cycles keep two block ops that touch one accumulator row at
least 16 cycles apart, more than the 3-cycle accumulate, so short M needs no
accumulator forwarding (an earlier draft said it did for M < 3). The
accumulator still holds off a conflicting write, as Gemmini's does, and both
cases get unit tests.

K and the operand SRAM size stay build parameters. Virgo's 128×64×128 tile
with a 128 KB operand SRAM (224 KB total SRAM) is not in the plan.

### 7.4 Still open

- Operand memory (raised in [cmu_person_b.md](cmu_person_b.md)): Virgo's
  array reads the 128 KB shared memory the cores also use; here it reads a
  64 KB operand SRAM only DXA fills (§4.2 row 4). Vortex shared memory is per
  core, so the faithful version means a new socket-level shared memory.
  Recommendation: keep the operand SRAM for the main results and report it
  as a v3.0 adaptation. To agree with Person B in week 6.
- Command progress uses retirement-count polling. Software consumption after
  STORE additionally requires the agreed visibility operation; implement and
  verify its socket ordering/drain and consumer cache synchronization.
- Protecting an operand slot from being overwritten while `COMPUTE` reads it:
  kernel polling (above) or back-pressure on DXA writes into a busy slot.
- rtlsim size cap (128³ proposed) with larger sweeps in SimX only.
- Unit-level overheads measured in `cmu_boundary` (§3.5): 59 idle cycles
  between COMPUTEs and a STORE that does not overlap the next tile, 91% of
  array time at full tiles. Overlapping commands in the sequencer (Person B)
  and either a second accumulator region (32 KB more SRAM, beyond Virgo) or
  storing a tile's rows while the next tile's first pass overwrites rows
  already stored. At 512³ they cost 2.4% and 3.2% of the run (§8.5). To decide
  before the equal-MAC runs.
- DXA reads in flight (`VX_CFG_DXA_MAX_INFLIGHT`, 8). With one DXA worker per
  socket, 8 reads cover the unit's 11.7 B/cycle up to about 43 cycles of
  read latency. The baseline's DXA runs at about 23–25 with the comparison's
  memory timing (33–38 with SimX's default, §8.5), so 8 is enough; 16 would
  leave margin. 32 did not change the baseline at dispatch queue 4 (§8.2),
  to recheck at queue 8. To agree with Person B and set the same in every
  design.
- Accumulator offload overlaps Project 14; the contribution here is
  cluster-level sharing and decode-shaped (skinny) GEMMs.
- One fused kernel is required (assignment, Method step 4). Virgo used the
  FlashAttention-3 forward pass (sequence 1024, head dimension 64, one head,
  batch 1) on its FP32 configuration, against the Ampere-style design only.
  Here the cores cannot write the operand SRAM (§4.2 row 4), so GEMM-2's P
  tile would go core → global memory → DXA. Person B implements this
  ownership path in the [fused MLP workload](cmu_fused.md), using two GEMMs
  with SIMT ReLU and FP16 conversion between them. Attention remains outside
  this workload.

---

## 8. Results

§8.1–8.2 are on `v3.0` (`7fe193695`), configurations of §4, SimX, fp16 in /
fp32 out; every run matches the CPU reference. §8.3–8.4 are the earlier runs
on upstream `942e381aa`, kept for their findings. §8.5 has preliminary
numbers for the unit, from its RTL with a DXA model, until the SimX
integration exists. §8.6 is area and timing, §8.7 energy. §8.1–8.4 use SimX's default
memory timing (HBM2 ticked once per core cycle); the final baselines below
and §8.5–8.7 use the comparison's: a 400 MHz core against 1 GHz HBM2 (§4),
on the tree with Person B's branch merged (`7a96d965a`).
Person B's integrated unit, measured in SimX, is in
[cmu_decode_scaling.md](cmu_decode_scaling.md); their configuration-matched
area, timing and power at 400 MHz are in [cmu_physical.md](cmu_physical.md).
Scripts for §8 are in `ci/cmu_gemm_eval/` (see its README); logs and compact
results are in `docs/results/cmu_gemm_eval/`.

**Final baselines for the comparison** (frozen hardware of §4: dispatch
queue 8 in every core; Hopper-style adds the 2-row B prefetch), 400 MHz core
and 1 GHz HBM2. Cycles (MAC utilization),
`MEM_CLOCK_RATIO=0.4 ci/cmu_gemm_eval/final_baselines.sh`, logs in
`docs/results/cmu_gemm_eval/logs/v30hbm/*_m0.4`:

| design | 256³ | 512³ | 1K³ | paper |
|---|---|---|---|---|
| Volta-style, stock `sgemm2_tcu` | 1,277,127 (5.1%) | 10,110,109 (5.2%) | 83,621,811 (5.0%) | 25.6 / 30.3 / 30.3% |
| Hopper-style, `sgemm_tcu_wg_tuned` | 179,366 (36.5%) | 1,101,483 (47.6%) | 7,854,183 (53.4%) | 60.5 / 72.8 / 77.0% |

At 375 MHz (`MEM_CLOCK_RATIO=0.375`, before the merge) they were
1,246,826 / 9,939,928 / 83,071,266 and 168,835 / 1,080,644 / 7,373,164.
The Hopper-style design now needs 2–7% more cycles (Volta-style 1–2%): the
faster core sees a relatively slower memory, and the merge changed SimX's
DXA, cache, memory and arbiter timing. With SimX's
default memory timing, before the merge
(`docs/results/cmu_gemm_eval/logs/v30final`), they were
1,259,942 / 10,036,388 / 85,067,610 cycles (5.2 / 5.2 / 4.9%) and
183,222 / 1,131,106 / 8,502,836 (35.8 / 46.4 / 49.3%). Instruction,
register, tensor-unit shared-memory and DXA line-read counts do not change.
DXA's shared-memory write requests do (1 → 3 per thousand MACs): after the
merge DXA writes element-sized requests that its drain gathers by bank row.
§8.7 counts bank writes from DXA's line reads, so it is unaffected.

Per thousand MACs at 1K³ (warp-wide register accesses, tensor-unit share in
parentheses): Hopper-style 21 GPR reads (17), 18 writes (16), 3.96 M kernel
instructions; Volta-style 649 (94), 331 (31), 360.9 M. Hopper-style
shared-memory read footprint at 256³: 5.0 MiB (stock kernel 8.0 MiB, paper
4 MiB). Queue 8 alone speeds the stock Volta-style kernel up by 15–21%; that
kernel stays untuned, since the comparison that matters is Hopper-style
against the unit.

### 8.1 Stock baselines on v3.0

Cycles (MAC utilization):

| design | 256³ | 512³ | 1K³ | paper |
|---|---|---|---|---|
| Volta-style, 8 cores, `sgemm2_tcu` | 1,595,920 (4.1%) | 12,536,484 (4.2%) | 99,963,534 (4.2%) | 25.6 / 30.3 / 30.3% |
| Hopper-style, 4 cores, `sgemm_tcu_wg_dxa` | 2,807,432 (2.3%) | 22,890,063 (2.3%) | 208,462,638 (2.0%) | 60.5 / 72.8 / 77.0% |

Per thousand MACs at 1K³: Volta-style 649 GPR reads (94 by the tensor unit),
331 writes (31), 360.9 M kernel instructions; Hopper-style 62 (18), 37 (16),
33.3 M. Hopper-style shared-memory read footprint at 256³: 8.0 MiB.

Against upstream `942e381aa` (§8.4), v3.0 runs Volta-style 5.5–7.3% faster
and Hopper-style 4.2–6.4% slower, consistently at every size, while every
per-MAC register, instruction and memory counter is identical. The
differences are the timing-model changes in that commit (warp issue order,
DRAM model), and the findings of §8.4 stand.

### 8.2 Tuned Hopper-style baseline

`tests/regression/sgemm_tcu_wg_tuned` (§7.2): one 8-warp CTA per core (4 × 2
warps, 32 × 32 output tile; with `ISSUE_WIDTH = 1` each warp is its own WGMMA
group), K = 64 per DXA stage, double-buffered, eight WGMMAs per warp between
barriers. The host pre-packs A and B into contiguous block-major stage tiles
(§4.2 row 8), and descriptors advance by constants. Run with
`ci/cmu_gemm_eval/tuned.sh <size> [perf class] [-D flags]`.

| version | 256³ | 512³ |
|---|---|---|
| stock kernel | 2,807,432 (2.3%) | 22,890,063 (2.3%) |
| tuned, row-major A | 278,662 (23.5%) | 1,989,968 (26.3%) |
| tuned, pre-packed A | 265,687 (24.7%) | 1,872,199 (28.0%) |
| + B-row prefetch (SimX) | 244,296 (26.8%) | 1,799,171 (29.1%) |
| + CTA swizzle, `GROUP_M = 4` | 262,599 (25.0%) | 1,756,611 (29.8%) |

**Tile-buffer stalls.** The tensor unit stages B in one shared-memory bank
row (`VX_tcu_bbuf.sv`, modelled the same in SimX's `TcuTbuf`). In this
configuration (8 banks, fp16, `TCU_FEDP2K`) one row is exactly one B block
and micro-ops run m inside n, so every second micro-op needs a new row,
fetched one read at a time with nothing ahead; A is re-read at the start of
every WGMMA. With single-issue cores there is one tensor block, so nothing
shares the refill: at 512³ the unit waits 2.2 cycles per micro-op on these
reads. RS mode (A through registers) is slower (315,010 cycles at 256³).

Decision (2026-11-14): add a B-row prefetch — a second row that loads the
next block of the same WGMMA while the current one serves — behind
`VX_CFG_TCU_BPREFETCH_ENABLE` (off = stock). In SimX it is done
(`sim/simx/tcu/tcu_{unit,tbuf}.*`): the serving slot's reads go ahead of the
prefetch slot's, and a prefetch is dropped when the next WGMMA starts. It
removes 55% of the stalls (4.58 M → 2.05 M at 512³) but only 4% of the cycles:
the stalls were mostly overlapped with the real limit below (RTL port and
parity at the end of this section). With the switch off, the modified SimX is cycle-identical to the
original (stock kernel at 128³: 359,158 both; tuned kernel at 256³: 258,642
with the original and the modified tile-buffer source). The swizzle row uses
a later kernel build whose code layout alone moves 256³ from 265,687 to
258,642 cycles at `GROUP_M = 1`, so compare it with that.

**The limit is inside the core, not in memory.** DXA looked like the
bottleneck at first: it delivers 8.6 B/cycle (32,768 lines at 256³, 277-cycle
average reads) against the 32 B/cycle four tensor units need at full rate
(0.125 B/MAC for a 32 × 32 tile), and 8.6 / 32 ≈ 27% matches. The
experiments rule it out (512³, prefetch on, `GROUP_M = 4`, 1,756,611 cycles):

| change | cycles | MAC util |
|---|---|---|
| 32 DXA requests in flight (from 8) | 1,757,285 | 29.8% |
| 4-bank L2 (from 1) | 1,749,099 | 30.0% |
| 32 accumulators per warp (32 × 64 tile, 25% fewer operand bytes per micro-op) | 1,626,451 | 32.2% |

A ceiling test (`-DCEILING_TEST`, wrong results by design) loads one stage
and then runs every stage's WGMMAs from it, with no DXA or barriers in the
loop: 256³ takes 205,563 cycles with prefetch (31.9%) and 218,803 without
(30.0%), and the scheduler still finds no ready warp 85% of the time. The
core hands the tensor unit about one micro-op every three cycles whatever the
data supply; the tuned kernel is already at that ceiling.

**The cause is the dispatch credit loop.** Issue may have at most
`DISPATCH_QUEUE_SIZE − 1` = 3 micro-ops per functional unit between issue and
the unit accepting them (`VX_scoreboard.sv`: credits spent at issue,
returned on accept; SimX `core.cpp` the same). A WGMMA sends everything to
the tensor unit, and the loop from issue through operand collection and
dispatch to the credit coming back is about 9 cycles: 3 / 9 is the one
micro-op per three cycles measured. More operand collectors do not help
(4 instead of 2: 218,613 cycles on the ceiling test); a deeper queue does:

| ceiling test, 256³, prefetch on | cycles | MAC util |
|---|---|---|
| `DISPATCH_QUEUE_SIZE = 4` (default) | 205,563 | 31.9% |
| `DISPATCH_QUEUE_SIZE = 8` | 155,082 | 42.3% |
| `DISPATCH_QUEUE_SIZE = 16` | 148,473 | 44.1% |

The queue and the B prefetch are two limits in series, so each does little
alone (512³, real kernel, `GROUP_M = 4`):

| configuration | cycles | MAC util |
|---|---|---|
| queue 4, no prefetch (`GROUP_M = 1`, earlier kernel build) | 1,872,199 | 28.0% |
| queue 4, prefetch | 1,756,611 | 29.8% |
| queue 8, no prefetch | 1,803,764 | 29.1% |
| queue 8, prefetch | 1,386,014 | 37.8% |
| queue 8, prefetch, 32 accumulators per warp (32 × 64 tile, 24 KB of shared memory) | 1,291,054 | 40.6% |
| same, `GROUP_M = 1` | 1,407,419 | 37.2% |
| same, `GROUP_M = 8` | **1,184,074** | **44.3%** |
| same, `GROUP_M = 16` | 1,234,138 | 42.5% |
| same, `GROUP_M = 4`, queue 16 | 1,290,932 | 40.6% |

At 1K³ with queue 8, prefetch and the 32 × 64 tile: 8,770,278 cycles (47.8%)
with `GROUP_M = 8`, 8,745,817 (48.0%) with 16. `GROUP_M = 8` is the kernel
default. Queue 16 gains nothing over 8. With the core no longer the limit,
L2 locality matters again, hence the swizzle's effect. The no-DXA ceiling
test with this tile reaches 48.2% at 256³.

**Prefetch depth.** `VX_CFG_TCU_BPREFETCH_DEPTH` sets how many rows run
ahead. Each row serves two micro-ops (about 2 cycles) and a read takes about
3, so one row ahead still stalls:

| 32 × 64 tile, queue 8, `GROUP_M = 8` | 512³ | 1K³ |
|---|---|---|
| depth 1 | 1,184,074 (44.3%) | 8,770,278 (47.8%) |
| depth 2 | **1,131,106 (46.3%)** | **8,502,836 (49.3%)** |

Letting an A stripe's reads overlap (tried in SimX) changes nothing: the
tile buffer issues one shared-memory read per cycle whatever the buffer, and
a single LMEM DMA port reads one 32-byte bank row per access. What remains is
a start-up of about 10 cycles per 32-micro-op WGMMA: its first micro-op only
reaches the tensor unit after the previous WGMMA's last one (issue keeps a
WGMMA's micro-ops together), then needs 4 A reads and 1 B read through that
port. Removing it would take a second LMEM port for the tensor unit or a
look-ahead into the queued next WGMMA.

**Decision (2026-11-14): the baseline hardware is frozen** at dispatch queue
8 (agreed with Person B, for every design) and a depth-2 B-row prefetch; no
second port or look-ahead.

**RTL prefetch.** `VX_tcu_bbuf.sv` implements the same design behind the
same switches. A ring of depth + 1 bank-rows holds the row serving the uops
(once the WGMMA has moved past slot A's demand fetch) and the next rows of
the same WGMMA. When a uop wants the first prefetched row the serving
pointer advances to it, even while its read is in flight, and the row left
behind is refilled with the next row ahead. Reads go one per cycle: demand
first, then the ring from the serving row outward. Each read carries its
ring row in the LMEM tag (tag value k + 1; `TCU_LMEM_TAG_VALUE_W` grows from 1
to 2 bits with the prefetch on). A new WGMMA drops the prefetched rows; a
row whose read is still in flight is reused only after the response returns
and is discarded. Sparse and K-major B keep the original slot path. Lint is
clean with the prefetch off and at depths 1 and 2.

An earlier RTL version promoted a prefetched row only after its data
arrived, so it fetched one row at a time and ran 11.5% slower than SimX; the
SimX/RTL traces (`ci/cmu_gemm_eval/dbg_parity.sh`) showed SimX overlapping two reads
instead, which the ring now does in both. SimX vs. rtlsim on one core
(Hopper-style per-core settings, queue 8, 32 × 64 tile, 64 × 128 × 128,
`ci/cmu_gemm_eval/tuned_parity.sh`), all runs correct:

| | SimX cycles | rtlsim cycles | gap |
|---|---|---|---|
| prefetch off | 57,236 | 60,227 | −5.0% |
| depth 1 | 41,158 | 43,026 | −4.3% |
| depth 2 | 39,558 | 40,734 | −2.9% |

The prefetch removes 30.9% of the cycles in SimX and 32.4% in RTL at depth 2.

`VX_CFG_DISPATCH_QUEUE_SIZE` is an existing parameter that SimX and RTL both
use, so the deeper queue needs no code change; it costs dispatch-buffer
entries for every functional unit, which the area report must include. It is
a core setting, so it should be the same in every design compared.

**What is left at small sizes: the C store.** Each 32 × 64 tile's fp32 C
(8 KB) leaves through the cores' write-through L1 as `store_matrix_sync`'s
scattered 8-byte writes, and costs about 6,600 cycles per tile with the tensor
unit idle. Measured with a persistent variant of the kernel (one CTA per core
walking its tiles, so each tile's first stage loads during the previous one):
256³ takes 187,366 cycles with the store and 133,999 without it (48.9% MAC
utilization; results wrong by design). That is about 28% of the run at 256³,
9% at 512³ and 2.5% at 1K³. Neither staging C through shared memory for
32-byte coalesced writes (195,750 cycles), a 64-entry L2 MSHR (182,586 for
the tuned kernel, against 183,222) nor L2 byte-dirty tracking (not modelled
by SimX) reduces it, and the persistent kernel by itself does not help
(187,366 against 183,222), so the tuned kernel stays non-persistent. The
cluster unit writes the same C through the same memory system, so this cost
applies to both designs; its C writer issues 64-byte rows from its own port.

### 8.3 Upstream `942e381aa`: initial configuration

These runs predate the paper review: `ISSUE_WIDTH=2` (two 32-MAC blocks per
core), one L1 per socket, 1 MB L2, 16 KB shared memory per core, sizes up to
512³. They stand as a record of the stock kernels' behavior; §8.4 supersedes
them for comparison with the paper.

SimX, fp16 in / fp32 out, stock test kernels (`sgemm_tcu`, `sgemm_tcu_wg_dxa`
with `WGMMA_NRC=16` and `DXA_DOUBLE_BUFFER`). All runs match the CPU
reference. MAC utilization is M·N·K ÷ (cycles × 64 × cores).

| kernel | 4 cores, 512³ cycles | MAC util | 2 cores, 512³ cycles | MAC util |
|---|---|---|---|---|
| WMMA | 4,922,182 | 10.7% | 5,466,918 | 19.2% |
| WGMMA-RS + DXA | 11,604,733 | 4.5% | 11,620,152 | 9.0% |
| WGMMA-SS + DXA | 11,581,380 | 4.5% | 11,577,521 | 9.1% |

Per-MAC traffic is the same at every size and core count (512³, 4 cores
shown), in warp-wide register accesses and shared-memory requests per
thousand MACs:

| kernel | GPR reads (tensor) | GPR writes (tensor) | LMEM requests, all | tile-buffer reads | DXA writes |
|---|---|---|---|---|---|
| WMMA | 119 (94) | 54 (31) | 0 | 0 | — |
| WGMMA-RS + DXA | 122 (63) | 67 (31) | 109 | 7 | 70 |
| WGMMA-SS + DXA | 71 (33) | 49 (31) | 92 | 22 | 70 |

SimX vs. rtlsim on one core (128×128×64): WGMMA-RS +2.8%, WMMA +2.9%, with
identical retired-instruction counts.

Findings:

1. **The register counters match the micro-op generator exactly.** A tensor
   micro-op is 32 MACs at NT=8; WMMA reads A, B and C (94 per kMAC = 3 per
   micro-op), WGMMA-RS reads A and C (2), WGMMA-SS reads only C (1, plus two
   descriptors per instruction). Every mode writes C once per micro-op. The
   C read and write that remain in SS mode, 31 + 31 per kMAC, are what an
   accumulator SRAM removes.
2. **The test makefiles default WGMMA to RS mode** (`tests/regression/common.mk`
   adds `-DWGMMA_RS` unless `-DWGMMA_SS` is given). Virgo's Hopper-style
   baseline is SS. SS halves the tensor unit's register reads (63 → 33 per
   kMAC) and cuts total register reads by 42% at the same cycle count.
3. **The stock WGMMA kernel is bound by the DXA engine, not the tensor unit.**
   Its cycles are the same on 2 and 4 cores. Each thread block is one
   warpgroup with a 16×16 output tile, and each DXA stage brings in K = 8, so
   the single DXA engine per socket handles 131,072 small transfers at about
   88 cycles each — which is the 11.6 M-cycle runtime. The scheduler is idle
   92% of the time. Hence §7.2.
4. **The shared-memory counter includes DMA traffic.** `lmem reqs` counts
   every bank request; in SS mode it equals DXA writes plus tile-buffer
   reads (70 + 22).
5. **The stock SS kernel reads ~3× the paper's shared-memory footprint**:
   11.5 MiB of tile-buffer reads at 256³, against 4 MiB for the paper's
   Hopper-style design with the same 16×16 accumulator tile.
6. WMMA scales poorly from 2 to 4 cores (5.5 M → 4.9 M cycles), most likely
   because all cores in a socket shared one L1 data cache; §8.4 gives each
   core its own.

### 8.4 Upstream `942e381aa`: corrected baselines

Configurations of §4, stock test kernels (`sgemm2_tcu`; `sgemm_tcu_wg_dxa`
with `-DWGMMA_SS`, `WGMMA_NRC=16`, `DXA_DOUBLE_BUFFER`), SimX. All runs match
the CPU reference (`sgemm2_tcu` with a K-scaled tolerance, as in
`sgemm_tcu_wg`; its fixed 10-ULP check fails above K = 128 on accumulation
drift alone).

MAC utilization:

| design | 256³ | 512³ | 1K³ | paper (256³ / 512³ / 1K³) |
|---|---|---|---|---|
| Volta-style (8 cores) | 3.9% | 3.9% | 3.9% | 25.6 / 30.3 / 30.3% |
| Hopper-style (4 cores) | 2.4% | 2.4% | 2.1% | 60.5 / 72.8 / 77.0% |

Per thousand MACs at 1K³ (warp-wide register accesses; tensor-unit share in
parentheses), plus kernel instructions:

| design | GPR reads | GPR writes | kernel instructions |
|---|---|---|---|
| Volta-style | 649 (94) | 331 (31) | 360.9 M |
| Hopper-style | 62 (18) | 37 (16) | 33.3 M |

Shared-memory read footprint at 256³: 8.0 MiB for the Hopper-style kernel,
against 4 MiB in the paper.

Findings:

1. **Both stock kernels are an order of magnitude below the paper.** Single-issue
   cores make the Hopper-style kernel's thread block a single warp with an
   8×16 tile, so each tiny DXA stage feeds even less compute than in §8.3.
   The tuned kernel (§7.2) is required before any comparison with the unit.
2. **The instruction structure matches the paper.** The Hopper-style design
   retires 9.2% of the Volta-style design's kernel instructions; the paper's
   ratios (Virgo at 0.5% of Volta-style and 8.0% of Hopper-style) put it near
   6%.
3. **Register traffic.** The Volta-style kernel reads registers 10× as often as
   the Hopper-style one, mostly address arithmetic and loads rather than the
   tensor unit's own 94 per kMAC. The Hopper-style design's remaining tensor
   register traffic is the C read and write per micro-op (18 + 16 per kMAC at
   64 MACs per micro-op), which is what the unit's accumulator SRAM removes.
4. **Small tiles double the shared-memory reads.** An 8×16 output tile reuses
   each B element 32 times and each A element 16 times, about 6 MiB at 256³
   before tile-buffer refetches; the paper's 16×16 tile reads 4 MiB.

Raw logs and `summary.csv` came from exploratory scripts (`baseline_v2.sh`,
`simx_sweep.sh`, `simx_sweep_ss.sh`, `parity.sh`) that are not in the repo;
`ci/cmu_gemm_eval/summarize.py` builds the summaries.

### 8.5 Preliminary unit numbers (RTL unit, DXA model)

Not yet the equal-MAC result. Until the unit is in SimX (Person B), its
numbers come from `cmu_gemm` (§3.5): the unit's RTL (ingress, sequencer,
datapath, C writer) runs a whole GEMM, A and B row-major, with DXA modelled
and the cores left out. Every run's C equals the reference.
`ci/cmu_gemm_eval/cmu_gemm_sweep.sh`, logs and `summary.csv` in
`docs/results/cmu_gemm_eval/logs/cmu_gemm`.

The model:

- **Kernel (§3.2), with no software cost.** Each 128 × 64 C tile is K / 64
  COMPUTEs and then a STORE. The sequencer's queue never waits for a
  command.
- **DXA, as SimX's `DxaCore` with one worker per socket.** Transfers run one
  at a time, A then B for each stage. Up to 8 line reads are in flight
  (`VX_CFG_DXA_MAX_INFLIGHT`), each returning after a fixed latency L. Lines
  drain in order as 32-byte beats, one per cycle, held back by the ingress
  while their slot is busy.
- **C writes:** accepted at one line per cycle.

**Choosing L.** SimX times a DXA transfer from the worker's start to its last
write. In the final Hopper-style runs, a 96-line transfer takes 382, 355 and
373 cycles at 256³, 512³ and 1K³, with all 8 slots often full. With 8 reads
in flight, such a transfer takes about L + 12 (L + 1) cycles, so
L ≈ 28, 26 and 28, and each size runs at its own L below
(`run_all.sh` derives them from the Hopper-style logs). At 375 MHz, before
the merge, the transfers took 328, 306 and 337 cycles (L ≈ 24, 23, 25); with
SimX's default memory timing, 501, 445 and 505 (L ≈ 33–38).

Cycles (MAC utilization at 256 MACs), and Hopper-style cycles ÷ unit cycles:

| | 256³ | 512³ | 1K³ |
|---|---|---|---|
| Hopper-style (§8, SimX) | 179,366 (36.5%) | 1,101,483 (47.6%) | 7,854,183 (53.4%) |
| unit, L = 28 / 26 / 28 | 72,981 (89.8%), **2.46×** | 557,261 (94.1%), **1.98×** | 4,382,733 (95.7%), **1.79×** |
| unit, L = 60 | 97,279 (67.4%), 1.84× | 759,871 (69.0%), 1.45× | 6,060,607 (69.2%), 1.30× |

At 375 MHz the ratios were 2.32×, 1.94× and 1.68×. The unit's cycles barely
move (L is below its DXA knee); the change is the baseline's.

MAC utilization against read latency at 512³:

| reads in flight | L = 1 | 20 | 35 | 45 | 60 | 80 | 120 |
|---|---|---|---|---|---|---|---|
| 8 | 94.2% | 94.1% | 94.0% | 90.1% | 69.0% | 52.1% | 35.0% |
| 16 | | | | | | 94.0% | 68.8% |

Findings:

1. **With DXA as fast as the baseline's, the unit needs 1.8–2.5× fewer
   cycles**: 1.98× at 512³ and 1.79× at 1K³. At 256³ the ratio is 2.46×,
   because the baseline loses more there to its C stores (§8.2). The ratio
   falls with size because the baseline's utilization rises (37 → 53%)
   while the unit is already at 90–96%.
2. **Below the DXA knee, what remains is the unit's own overhead.** At 512³
   the 557,261 cycles break down as:

   | part | cycles | share |
   |---|---|---|
   | block ops | 524,288 | 94.1% |
   | 224 gaps between COMPUTEs, 59 cycles each | 13,216 | 2.4% |
   | 31 tile boundaries, 576 cycles each, mostly the 514-cycle STORE | 17,856 | 3.2% |
   | start-up (1,327) and tail (574) | 1,901 | 0.3% |

   The overlap items in §7.4 would take it to about 99.5%.
3. **The DXA knee is at about 1.6× the measured latency.** 8 reads in
   flight deliver 512 B per L + 1 cycles. A stage needs 24 KB per 2,107
   cycles (11.7 B/cycle), so above L ≈ 43 every COMPUTE waits on DXA, and
   the STORE hides inside that wait. The baseline's L is 26–28 (33–38 with
   SimX's default memory timing). At L = 120 the unit is slower than the
   baseline. 16 reads in flight move the knee to about L = 86 (§7.4).
4. **The unit reads half the operand bytes.** Its 128 × 64 tile needs 24 KB
   per K step: 6 MiB at 512³ and 48 MiB at 1K³. The baseline's DXA reads
   12 MiB and 96 MiB with its 32 × 64 per-core tiles.

Not modelled, and all in the unit's favour (the SimX runs will include them):

- **Cores and kernel.** The run leaves out the kernel launch, the leader
  warp's command and DXA issue, and polling. The baseline's cycles include
  all of these.
- **Memory.** Reads have one fixed latency: L2 misses don't vary it, and the
  DXA reads and C writes don't contend at the socket arbiter. A and B do not
  fit in the 512 KB L2 at 512³ or above in either design.
- **Simulator.** The baseline comes from SimX and the unit from RTL. SimX/RTL
  parity for the unit is a week-9 item.

### 8.6 Area and timing (ASAP7)

The flow is Vortex's Yosys/OpenSTA flow (`hw/syn/yosys`): ASAP7 RVT cells, TT
corner, flattened and mapped by ABC without retiming, then OpenSTA. Each
target has an entry in `hw/syn/yosys/dut/catalog.mk`. Runs use
`ci/cmu_gemm_eval/area.sh <MHz> <target>...` with logs in
`docs/results/cmu_gemm_eval/logs/area`; `ci/cmu_gemm_eval/area_tree.py` breaks a
run's area down by module.

This is the large-GEMM configuration of §4 at 400 MHz, with the HardFloat
baseline that matches Virgo's arithmetic. Person B's
[cmu_physical.md](cmu_physical.md) evaluates the integrated unit against the
TFR baseline in its own configuration; the two sets of tables use
different configurations and should not be combined.

The targets:

| target | top | what it is |
|---|---|---|
| `cmu` | the `cmu_boundary` top | the whole unit without its command block: ingress, sequencer, datapath (array, operand SRAM, accumulator SRAM, 16 fp32 adders) and C writer |
| `cmu_pe` | one cell | |
| `cmu_cmd` | the command block | Person B's block, 4 clients |
| `tcu_hopper` | `VX_tcu_unit_top` | one core's tensor unit in the Hopper-style configuration of §4 (NT = 8, WGMMA, `TCU_FEDP2K`, depth-2 B prefetch, fp16 only), with Vortex's default TFR fused dot products |
| `tcu_hopper_bhf` | `VX_tcu_unit_top` | the same, with HardFloat dot products |

`VX_cmu_pe` is `keep_hierarchy`. The flat run then synthesizes the cell once
and places 256 copies; flattening all 256 needs about 10 GB in Yosys.

**SRAM.** SRAMs are blackboxed and costed by the flow's per-bit estimate:
0.1 µm² per bit plus 100 µm² per macro, the same for single- and dual-port.
It is applied the same way to the shared memory (8 single-port banks per
core).

**Clock.** Every target is synthesized at 400 MHz with `ABC_COMB_DCH=1`
(§4), on the merged tree. Without `&dch`, each target synthesized to the same
netlist at 375 MHz and at 800 MHz; that earlier set is in
`docs/results/cmu_gemm_eval/syn/*_f375_*` and `*_f800_*`.

| target | logic area (µm²) | Fmax | limited by |
|---|---|---|---|
| one CMU cell, alone | 379 | 398 MHz | an input port's constrained delay into the FMA |
| `cmu` (256 cells + rest) | 108,968 (cells 98,022, 383 each) | 406 MHz | a cell to the cell below it: the FMA, all in one cycle |
| `cmu_cmd` | 3,606 | 1.3 GHz | |
| tensor unit, TFR | 15,172 per core | 771 MHz | |
| tensor unit, HardFloat | 34,548 per core | 739 MHz | the dot product, multiplier to the first adder |

Against the earlier set (375 MHz, no `&dch`): the CMU is 12.5% smaller
(124,526 µm²) and was limited at 387 MHz; the HardFloat unit is 5.7%
smaller (36,647) and the TFR unit 12.6% (17,365), which also has Person B's
lane-mask fix (below). Both tensor units were limited at 653–657 MHz by
WGMMA shared-memory operand-fetch control (1.48–1.49 ns), which is no
longer their critical path. `cmu_cmd` grew from 2,876 µm² with the merge of
Person B's command-block changes. The TFR unit's critical path runs between
flip-flops that flattening left without names, and was not traced.

**Tensor-unit wrapper and HardFloat latency.** The tensor-unit numbers
committed in b0a4d8d0a (9,822 and 31,946 µm² at 909 and 860 MHz, logs in
`docs/results/cmu_gemm_eval/logs/area/old_wrapper`) were too small. The synthesis wrapper
`hw/unittest/tcu_unit/VX_tcu_unit_top.sv`:

- tied `cta_id` and the WGMMA uop fields (`cd_nregs`, `a_from_smem`,
  `is_first_uop`, `is_last_uop`) to 0;
- declared its shared-memory port with a 1-bit tag and the default
  attribute width, where the core uses `TCU_LMEM_TAG_W` and
  `LMEM_DMA_ATTR_W`. The unit assigns to that port as whole packed structs,
  so the request address came out of always-zero bits;
- tied the shared-memory response tag to 0. That tag routes each response
  back to its operand buffer.

Synthesis therefore removed much of the shared-memory operand fetch that
the tuned kernel (WGMMA-SS) uses. The wrapper now declares the port as the
core does and brings these fields and both tags out as ports.

Separately, `VX_config.toml` gave the HardFloat dot product 13 pipeline
stages under `VX_CFG_TCU_FEDP2K`, which has 16 (the doubled width adds a
reduction level). RTL simulation stopped on the dot product's latency
assertion, and synthesis sized the unit's delay line and metadata queue
for 13. A `tcu_latency_bhf_2k` entry now covers it.

Together these fixes add 15% to both units. With the fixed wrapper, the TFR
unit's RTL replays the port traces of all four cores from the full-GPU RTL
simulation (§8.7) without a mismatch.

**TFR lane mask.** The synthesized TFR unit still did not replay: its
results differed from the RTL's. Under `VX_CFG_TCU_FEDP2K`
each TFR dot product has 2·N = 8 fp16 lanes, and the multipliers read the
valid mask at 4 bits per lane, up to bit 31. The mask was
`TCU_MAX_INPUTS` = 16 bits, sized for N = TC_K. Verilator reads the missing
bits as 1, so RTL simulation was correct; Yosys reads them as 0 and removed
lanes 4–7 of every dot product. Person B's fix is the one in the tree:
`TCU_MAX_INPUTS` is sized by `TCU_WG_FEDP_K`, the sparse block takes
`N = FEDP_K`, and `VX_tcu_fedp_tfr` drives an all-ones mask when
`LANE_MASK == 0`. `ci/test_tcu_lane_mask.py` synthesizes the lane mask with
and without `VX_CFG_TCU_FEDP2K` and checks that every lane stays enabled.
The TFR numbers here use that fix; the TFR unit's netlist replays all four
cores' traces of §8.7 without a mismatch. The earlier 375 MHz set used a
fix of ours that padded the mask with 1s past bit 15: one dot product
synthesized on its own matched RTL on 20,000 random fp16 inputs and grew
from 915 to 1,605 µm², and the TFR unit from 11,340 to 17,365 µm² (logs of
the pruned run in `docs/results/cmu_gemm_eval/logs/area/lane_mask_pruned`).
RTL behaviour and every cycle count are the same under both fixes. The
HardFloat dot product does not use this mask.

Per socket (256 MACs). Logic is the tensor hardware; SRAM is the shared
memory plus the unit's operand and accumulator SRAMs (§4.1):

| design | logic | logic per MAC | SRAM | total |
|---|---|---|---|---|
| Hopper-style, TFR | 60,688 | 237 | 108,058 (4 × 32 KB) | 168,746 |
| Hopper-style, HardFloat | 138,193 | 540 | 108,058 | 246,251 |
| CMU | 112,574 | 440 | 134,772 (4 × 16 KB + 64 KB + 32 KB) | 247,346 |

Findings:

1. **With the same arithmetic, the unit's logic is 19% smaller than the
   baseline's.** Virgo §5.3 says both its tensor core and its matrix unit
   use "fully-pipelined 1 op/cycle hardfloat units", and so does the
   HardFloat row here. Against it the CMU's logic is 0.81× and the whole
   socket 1.00×: the 32 KB of SRAM the unit adds (§4.1) cancels the logic
   it saves. A third of each tensor unit is flip-flops (12,080 of
   34,548 µm²), the A and B operand buffers among them; the CMU keeps its
   operands in SRAM, in the SRAM column.
   Virgo reports its SoC 3.0% larger than its Hopper-style design. Our
   figure leaves out the cores, L1 and L2, which are the same in both.
2. **Against Vortex's default tensor unit, the unit is 1.85× the logic.**
   The TFR dot product multiplies 2·TC_K pairs and rounds once. The cell
   rounds an fp32 FMA at every one of the 256 MACs, with format conversions
   on both sides. That makes the TFR-based socket 1.47× smaller in total.
3. **The unit closes at 406 MHz, the baseline at 739–771 MHz.** The cell
   matches Gemmini's with `tile_latency = 0`, as Virgo configures it: the
   whole FMA sits between two cells' registers.
   Virgo synthesized its designs at 400 MHz (16 nm, §5.3) and does not
   report a higher clock for any of them. The comparison does the same:
   every design runs at 400 MHz (§4), which the unit meets with 0.036 ns of
   slack, so the cycle ratios of §8.5 are time ratios. A cell synthesized
   alone misses 400 MHz by 0.014 ns, on a path from its `in_valid` input
   port, whose delay the SDC sets; inside the unit no such port delay
   applies, and the worst path, cell to cell, meets 400 MHz. The slack is from synthesis at the TT
   corner without placement. If placement lowers the cell's Fmax, the
   common clock goes down with it and the cycle ratios still hold.
   Pipelining the cell's FMA (2–3 stages, a new A skew and a longer drain)
   would let the unit clock near the baseline, but departs from Virgo's
   `tile_latency = 0` and was not taken.

### 8.7 Energy (ASAP7 logic, CACTI 7 memories)

Energy of one 256³ fp16 GEMM with fp32 accumulation, per socket (256 MACs),
at the common 400 MHz. Scripts are in `ci/cmu_gemm_eval/power/`; `energy.py`
adds everything up. The traces (several GB) are not in the repo; the
scripts regenerate them. The replay summaries and power reports are in
`docs/results/cmu_gemm_eval/syn/`, the table in
`docs/results/cmu_gemm_eval/energy_256.csv`, and `energy.py` reproduces the
table from those files alone (see `ci/cmu_gemm_eval/README.md`).

**Logic: gate-level replay.** Each design's RTL simulation writes a port
trace of its tensor hardware. The trace is replayed into the mapped 400 MHz
netlist of §8.6, which checks every output on every cycle. The replay writes
SAIF activity, and OpenSTA reports power with the ASAP7 RVT TT library and
the synthesis SDC (`hw/syn/yosys/run_sta.tcl`). Every replay below matches
its RTL trace on every cycle.

- CMU: `hw/unittest/cmu_gemm` runs the RTL unit with the DXA model of §8.5
  (8 reads in flight, 28-cycle reads). It takes 72,981 cycles at 89.8% MAC
  utilization, and C matches the reference. Each of the 256 cells is
  replayed from its own trace (`cmu_pe_tracer.sv`, `pe_power.sh`). The rest
  of the unit (ingress, sequencer, datapath control, the 16 fp32 adders, C
  writer) is replayed with the cells in RTL; for power, they are reduced to
  empty shells (`top_power.sh`).
- Hopper-style: a full-GPU RTL simulation of the tuned kernel in the
  configuration of `final_baselines.sh hopper` (`tcu_trace_run.sh`), with
  `tcu_tracer.sv` bound into each core's tensor unit. It takes 154,936
  cycles with TFR dot products and 154,589 with HardFloat (SimX: 179,366).
  The instruction count is the same. Each of the four cores' traces is
  replayed into the tensor-unit netlist (`tcu_power.sh`).

ASAP7's flip-flops are Verilog UDPs. Verilator 5.050 lets their data pass
through on the clock edge that captures it, so the replays use an
edge-triggered model of the one flop the netlists use, `DFFHQNx1`
(`sim_cells.py`).

**Active and total.** Neither design has clock gating, so a unit with
nothing to do still draws most of its power: the TFR unit draws 6.79 mW idle
against 9.97 mW at work. Idle power comes from the same netlist replaying its
own reset and idle cycles for 20,000 cycles (`idle_trace.py`,
`idle_power.sh`). As in Virgo, the headline is *active* energy:

- active = (power − idle power) × replayed cycles ÷ 400 MHz;
- total = active + idle power × the GEMM's cycles ÷ 400 MHz.

**Memories: accesses × energy per access.** The flow blackboxes every SRAM
(§5), so SRAM, register file and L2 energy is accesses × CACTI 7 energy per
access. CACTI's smallest node is 22 nm (itrs-hp, 360 K, one bank per RAM,
`cacti_run.py`); the energies are scaled to 7 nm by DeepScaleTool's energy
factor, 0.11/0.30. Energy per access at 22 nm, before scaling:

| RAM | organisation | read pJ | write pJ |
|---|---|---|---|
| shared-memory bank, Hopper-style | 1024 × 32 b | 1.03 | 0.83 |
| shared-memory bank, CMU design | 512 × 32 b | 0.56 | 0.61 |
| register-file bank | 64 × 256 b, 1R1W | 3.18 | 4.31 |
| CMU operand SRAM bank | 512 × 256 b, 1R1W | 5.35 | 14.87 |
| CMU accumulator SRAM | 512 × 512 b, 1R1W | 15.11 | 34.14 |
| L2 bank | 128 KB, 8-way, 64 B lines | 88.19 | 91.42 |

- CMU access counts are analytic (§3.4, §4.1). They were checked against
  the SRAM enables in the gate-level replay of a 128×64×64 GEMM.
- Baseline access counts come from SimX's counters for the same GEMM:
  - shared memory: the tensor unit's reads (each 32-byte row reads 8 banks)
    and the DXA writes (each 64-byte line writes 16 banks);
  - register file: the tensor instructions' reads and writes;
  - L2: the DXA reads.
- Both designs write C once: 256² × 4 B of L2 writes.

Not counted in either design: the cores' pipelines, their other register
file traffic, the L1 caches and DRAM.

**Results.** One 256³ GEMM per socket, energy in nJ
(`docs/results/cmu_gemm_eval/energy_256.txt`). The CMU's logic is its 256
cells (11,798 nJ) plus the rest of the unit (518 nJ):

| active energy (nJ) | CMU | Hopper-style, HardFloat | Hopper-style, TFR |
|---|---|---|---|
| tensor logic | 12,316 | 12,272 | 5,532 |
| operands: CMU operand SRAM / shared memory | 279 | 617 | 617 |
| accumulators: CMU accumulator SRAM / register file | 1,184 | 738 | 738 |
| L2 | 535 | 932 | 932 |
| **active energy** | **14,313** | **14,560** | **7,819** |
| per MAC | 0.85 pJ | 0.87 pJ | 0.47 pJ |
| GEMM time | 182.5 µs | 386.5 µs | 387.3 µs |
| active power (active energy ÷ time) | 78.4 mW | 37.7 mW | 20.2 mW |
| idle power of the logic | 20.3 mW | 81.2 mW | 27.2 mW |
| total energy, idle power included | 18,017 | 45,941 | 18,339 |

At 375 MHz without `&dch` (`energy_256_f375.txt`) the active energies were
15,909, 15,479 and 8,805 nJ. The memory terms are unchanged; the logic
terms fell by 11% (CMU), 7% (HardFloat) and 15% (TFR) with the smaller
netlists of §8.6.

Leakage, not in the energies above: logic leakage from OpenSTA, plus CACTI
leakage (22 nm, not scaled) of the SRAMs that differ between the designs.
For the CMU these are the operand and accumulator SRAMs and 4 × 16 KB of
shared memory; for the baseline, 4 × 32 KB of shared memory.

| leakage | CMU | HardFloat | TFR |
|---|---|---|---|
| logic | 0.06 mW | 0.09 mW | 0.04 mW |
| SRAM | 67.8 mW | 47.6 mW | 47.6 mW |
| over the GEMM | 12.4 µJ | 18.4 µJ | 18.4 µJ |

Findings:

1. **Against the HardFloat baseline the CMU's active energy is about the
   same (−1.7%), not Virgo's 32.5% lower.** Logic is 84–86% of active
   energy in both, and per MAC it is equal: 0.73 pJ for the CMU (0.70 in
   the cells) against 0.73 pJ. Memory energy is 13% lower (2.00 against
   2.29 µJ), which leaves the total 2% lower. (At 375 MHz without `&dch`
   the CMU was 2.8% higher.) Virgo credits most of its saving to the
   SIMT core: fewer retired instructions and register-file accesses (§1).
   The cores' pipelines are outside this model in both designs. The
   baseline's cores issue tensor instructions for the whole GEMM, while the
   CMU design's leader warp issues a few commands, so counting the cores
   would add more to the baseline than to the CMU.
2. **Operand reads are 55% lower and L2 43% lower, but accumulators cost
   60% more.** The operand SRAM reads 2.25 MiB for the GEMM, the figure
   Virgo reports. The baseline's tensor units read 5.0 MiB of shared memory
   (Virgo's Hopper-style design: 4 MiB). L2 reads halve: 0.75 MiB against
   1.5 MiB. The accumulator SRAM moves 8 MiB against the register
   file's 16.5 MiB. In CACTI, though, a 64-byte access to the 32 KB SRAM
   costs 2.4× (read) to 4.0× (write) per byte what a 32-byte access to a
   2 KB register-file bank does. So the accumulator SRAM costs 1.18 µJ
   against the register file's 0.74 µJ. Virgo attributes part of its saving
   to keeping accumulators in a single-banked SRAM instead of the register
   file; with CACTI's figures, that part does not appear here.
3. **With idle power included, the CMU uses 0.39× the HardFloat
   baseline's energy.** Neither design gates its clocks. The CMU idles at
   20.3 mW and the four HardFloat tensor units at 81.2 mW; a third of each
   unit is flip-flops (§8.6). The baseline also runs 2.1× as long. This
   saving comes from finishing sooner on ungated hardware, which is why
   Virgo, and the headline here, use active energy. Active power, Virgo's
   other metric, is 2.1× the baseline's (78.4 against 37.7 mW), because the
   CMU does the same work in 0.47× the time.
4. **Against Vortex's TFR tensor unit, the CMU's active energy is 1.83×**,
   all of the difference in logic. The TFR dot product rounds once per 8
   products and spends 0.33 pJ per MAC, against the cells' 0.70. With idle
   power included the CMU is 2% lower (18.0 against 18.3 µJ).
5. **Leakage favours the CMU over the GEMM: 0.67×.** CACTI's 22 nm
   high-performance cells put SRAM leakage in the tens of mW, far above
   7 nm SRAM, so only the comparison is meaningful. The CMU's SRAMs, 32 KB
   more than the baseline's, leak 1.42× as much, but the CMU finishes in
   less than half the time.

Caveats:

- The CMU runs in a unit test with a DXA model; the baseline runs in a
  full-GPU RTL simulation. The CMU's cycle count waits on the SimX socket
  integration (Person B).
- Baseline logic energy uses the RTL simulation (154,936 and 154,589
  cycles). Its memory access counts come from SimX (179,366 cycles). Both
  run the same kernel with the same instruction count, and the counts
  depend on the tiling, not on timing.
- The netlists are synthesized only: no placement, wires or clock tree. A
  clock tree would raise both designs' idle power.
- One energy factor scales CACTI's 22 nm figures to 7 nm for every RAM.

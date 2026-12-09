# Physical evaluation: report and presentation contribution

Use this contribution with the [performance study](cmu_decode_scaling.md).
The complete method, numeric tables, tool versions and reproduction commands
are in [the physical evaluation](cmu_physical.md). Figure source data and
replayable evidence are in [the results directory](../results/cmu_physical/).

## Report text: implementation and timing

We evaluate the integrated cluster matrix unit against four per-core TFR
units, each configuration providing 256 installed FP16 MACs per cycle.
Both use four cores, eight threads and eight warps per core, single issue,
32-KiB local memory per core, and no L2/L3 cache. We synthesize the complete
CMU command/compute/store boundary and a tensor-unit wrapper exposing the
complete dispatch payload. Standard-cell area and timing use ASAP7 RVT TT.
At a 2.5 ns clock period, 0.05 ns uncertainty and 0.125 ns input/output delay,
CMU setup slack is +0.0356 ns; the per-core TFR unit has +1.1870 ns slack.
Combinational ABC rewriting achieves CMU closure without retiming or changing
its architectural latency. This establishes component setup feasibility at
400 MHz before placement; ideal clocks, absent routed parasitics and
blackboxed SRAM access timing limit the conclusion.

The final CMU logic occupies 112,661 µm², compared with 57,818 µm² for four
TFR units. Adding the stated SRAM-area proxy gives 299,862 versus 165,875 µm²,
including the same 128-KiB total local memory but excluding architectural
register files, CPU logic, caches and shared interconnect. CMU's dedicated
64-KiB operand and 32-KiB accumulator storage contributes to this difference.
Equal installed MAC throughput therefore does not imply equal area. These
configuration-matched figures supersede the earlier 16-KiB-per-core memory
allocation; Louis's original 387 MHz result remains documented separately.

Reconciliation also exposed a FEDP2K mask-width error: the arithmetic doubled
while the valid mask retained the ordinary width. Synthesis removed upper
products after encountering undefined bit selections. The corrected mask
covers every product, and a synthesis regression rejects the original error.
The final baseline area and power use this corrected arithmetic. Historical
specialized-wrapper area estimates are excluded from the comparison.

## Report text: power method

For each fused-MLP shape we collect full-library RTL switching activity over
the complete device launch, plus an initialized 1,024-cycle idle interval.
Mapped register identities and polarity are reconciled with simulation;
more than 99.9% of mapped state is directly annotated, and OpenSTA propagates
remaining activity. Reports that do not converge are rejected. Logic energy
is average logic power times the exact capture duration, with a separate
idle-subtracted quantity. All four baseline units are counted, including
units that do not participate in a skinny workload.

Bank-level read/write counters provide access counts for the CMU operand
and accumulator SRAMs, architectural register files and local memory. Each
access is charged at the full bank-word width. CACTI supplies a separate,
unscaled 22-nm, 0.8-V access-and-leakage proxy; logic uses ASAP7 at 0.7 V.
The memory and logic columns should remain separate in the paper. Their sum
is only an illustrative mixed-node component estimate. CPU logic, caches,
shared DXA/socket logic, external DRAM, host transfers, gate-delay glitches,
a physical clock tree and measurement-only instrumentation are outside this
evaluation.

## Report text: results

Initialized idle logic power is 23.27 mW for CMU and
25.24 mW for all four TFR units. Across the ten shapes,
CMU logic power ranges from 35.47 to 69.42 mW;
the four-unit baseline ranges from 25.72 to 34.22 mW.
CMU consumes less gross logic energy in 5 of ten shapes. Including the
separate memory access/leakage proxy gives lower illustrative component energy
in 6 of ten shapes. The shape-specific result, higher CMU area, and
excluded system components prevent a universal whole-system efficiency claim.

## Presentation contribution

### Slide 1 — The integrated CMU meets the 400 MHz setup target

- 2.5 ns period, 0.05 ns uncertainty, 0.125 ns I/O delay.
- CMU: **+0.0356 ns**; per-core TFR: **+1.1870 ns**.
- Combinational mapping improvement; no CMU pipeline or cycle-model change.
- State the scope on the slide: **pre-layout component setup, SRAM timing excluded**.

Speaker note: Louis's 387 MHz result was real. The first 333 MHz diagnostic
used older tools and is superseded. The final frequency is supported by a
fresh synthesis and timing run on the integrated configuration.

### Slide 2 — Equal MAC capacity costs more area for CMU

| Area boundary | CMU | Four TFR units |
|---|---:|---:|
| Logic | 112,661 µm² | 57,818 µm² |
| Logic + dedicated/local SRAM proxy | 299,862 µm² | 165,875 µm² |

Both configurations have 256 installed FP16 MACs/cycle and 128 KiB of local
memory. CMU adds 96 KiB of dedicated storage. Exclude RF, cores and caches
explicitly. Use the corrected complete tensor wrapper and FEDP2K arithmetic.

### Slide 3 — Energy depends on shape and on the accounting boundary

Insert [the physical-cost figure](../results/cmu_physical/physical-costs.png).
Its panels separate active logic power, gross logic energy, and memory-proxy
energy. Read numeric values from [the energy table](../results/cmu_physical/power_energy.csv).
Report the initialized idle baseline alongside active power; avoid describing
an idle-subtracted result as total workload energy.

Speaker note: CMU has lower logic energy in 5/10 shapes and lower
illustrative mixed-node component energy in 6/10. Discuss individual
shapes using the final table.
A lower execution time alone does not establish lower energy. Do not extend
this microbenchmark result to full model-serving decode or whole-chip energy.

### Slide 4 — Evidence and limits

- Complete setup reports and constraints; raw workload logs and RAM counters.
- Mapped netlists, measured per-instance SAIF, library and tool revisions.
- SHA256-verified archive and independent energy-table regeneration.
- CPU-reference validation and unchanged 5% RTL/SimX parity criterion.
- Pre-layout logic estimates and a separate memory proxy, with no claim of
  routed signoff, full-chip power, or universal arithmetic validation.

# Integrated CMU physical evaluation

The final comparison targets **400 MHz**, matching the clock reported for
Virgo in the project's design note. The complete integrated CMU meets the
2.5 ns setup constraint with **+0.0356 ns slack** before placement. The
matched per-core TFR tensor unit has **+1.1870 ns slack**. These are setup
results at ASAP7 RVT TT, not post-route signoff or a measured maximum frequency.

Ready-to-use [report text and slide contributions](cmu_physical_contribution.md)
accompany the numeric evidence.

## Configuration and boundary

This study uses the four-core configuration from
[the decode/scaling study](cmu_decode_scaling.md): one socket, eight threads
and eight warps per core, single issue, dispatch depth eight, 32-KiB local
memory per core, and L2/L3 disabled. Both backends install 256 FP16 MACs/cycle.
The TFR baseline uses FEDP2K and depth-two B prefetch. Only the four-core case
is an equal-installed-MAC comparison.

`VX_cmu_core_top` includes the command frontend, command adapter, ingress,
sequencer, array, accumulator update and C writer. The comparison baseline
is four independently exercised `VX_tcu_physical_top` instances. The area and
logic-power boundaries exclude CPU cores, caches, shared DXA/socket logic,
external DRAM and host transfers. Register-file and local-memory energy is
accounted separately from accelerator logic. Measurement-only performance
counters and `POWER_TRACE` monitors are excluded from synthesized area/power;
the capture builds enable them to obtain workload and memory counters. They
observe execution without changing datapath control or pipeline latency.

| Component | CMU | Four TFR tensor units |
|---|---:|---:|
| Mapped logic area, µm² | 112,661.439 | 57,817.806 |
| Dedicated operand/accumulator SRAM estimate, µm² | 79,143.200 | 0 |
| Matched 128-KiB local memory estimate, µm² | 108,057.600 | 108,057.600 |
| Logic + these SRAM estimates, µm² | 299,862.239 | 165,875.406 |
| Setup slack at 400 MHz, ns | +0.0356 | +1.1870 |

The SRAM area model remains the original open-flow proxy: 0.1 µm²/bit plus
100 µm²/macro, without a port-count penalty. The local memory has eight banks
per core. CMU adds four 16-KiB operand banks and one 32-KiB accumulator bank.
Register files, cores and caches are excluded from this area table. It is
not a whole-chip area comparison.

## Power and energy results

All 20 workload captures and both idle-capture processes pass the CPU
reference. Every accepted power report converges. The table uses the refreshed
RTL launch duration at 400 MHz; it includes accelerator idle time within that
launch. TFR values sum all four units, even for single-CTA skinny shapes.
Energy columns are gross launch energy, not idle-subtracted energy.

| M × K | CMU logic, mW | 4× TFR logic, mW | CMU logic, µJ | TFR logic, µJ | CMU memory proxy, µJ | TFR memory proxy, µJ |
|---|---:|---:|---:|---:|---:|---:|
| 1 × 64 | 35.469 | 25.721 | 0.925 | 2.344 | 0.794 | 2.017 |
| 1 × 256 | 38.216 | 26.069 | 1.478 | 3.049 | 1.183 | 2.630 |
| 1 × 1024 | 43.443 | 26.526 | 3.865 | 5.828 | 2.735 | 5.073 |
| 1 × 4096 | 45.852 | 26.825 | 13.368 | 16.972 | 8.986 | 14.882 |
| 4 × 256 | 43.264 | 26.954 | 1.938 | 3.172 | 1.379 | 2.646 |
| 16 × 256 | 50.020 | 27.261 | 3.469 | 3.286 | 2.169 | 2.709 |
| 33 × 192 | 51.719 | 27.349 | 5.225 | 3.861 | 3.165 | 3.302 |
| 64 × 256 | 54.422 | 28.491 | 9.488 | 4.498 | 5.528 | 3.711 |
| 128 × 256 | 55.721 | 29.396 | 17.490 | 8.132 | 9.995 | 6.614 |
| 128 × 4096 | 69.417 | 34.224 | 79.744 | 40.913 | 40.948 | 31.997 |

| Initialized idle (1,024 clocks) | CMU | Four TFR units |
|---|---:|---:|
| Logic power, mW | 23.273 | 25.240 |
| Memory proxy average power, mW | 29.567 | 20.648 |

CMU has lower logic launch energy in **5/10** shapes and lower
illustrative mixed-node component energy in **6/10** shapes.
These are workload-specific component results, not a universal or whole-chip
energy advantage. Memory columns include access energy and leakage under the
separate CACTI model. Do not interpret their sum with logic as a characterized
single-process ASIC result.

[The complete CSV](../results/cmu_physical/power_energy.csv) includes exact
durations, logic internal/switching/leakage breakdowns, idle-subtracted logic
energy, bank read/write counts and memory access/leakage components.

![Component power and energy](../results/cmu_physical/physical-costs.png)

The [parity table](../results/cmu_physical/rtl_simx_parity.csv) compares these
20 refreshed RTL launches to the unchanged four-core SimX study. Retired
instructions match exactly and every cycle gap remains below the existing 5%
limit. The archive also includes 13 passing focused Python/synthesis checks,
ten exact arithmetic cases, the failing-before/passing-after mask regression,
and the separately labeled pre-existing rounding diagnostic. The existing
XRT study is preserved; these new captures exercise processor RTL through
`rtlsim`, not a new FPGA or XRT signoff run.

## Reconciliation with Louis's 387 MHz result

Louis's December 4 commit `f1c5b4043` reported 387 MHz and approximately
+0.05 ns slack at 375 MHz. Its section 8.6 and original target definitions
are preserved; the referenced external `p8-runs` directory was not present
in either branch and has not been reconstructed or represented as original
raw evidence.

The first local experiment accidentally used older installed analysis tools
(Yosys 0.57 and OpenSTA 2.7). Its complete-CMU result failed 375 MHz by
0.2955 ns and passed a diagnostic 333 MHz check by 0.0341 ns. Those results
are superseded and are not the project's selected frequency.

The repository-pinned tools (Yosys 0.69, sv2v 0.0.13-13, OpenSTA 3.1.0)
restore +0.0518 ns at 375 MHz on the integrated CMU. Their ordinary mapping
misses 400 MHz by 0.1115 ns. Enabling the opt-in `ABC_COMB_DCH=1` inserts
`&dch -f` before `&nf`, improving the combinational mapping. The final result
passes 400 MHz by 0.0356 ns and reduces logic area. A fresh synthesis run
reproduced that result. This CMU timing optimization introduces no retiming, pipeline stages,
arithmetic RTL changes or cycle-model changes. The separate baseline mask
correction below restores the intended synthesized arithmetic.

Clock uncertainty is 2% of the period (0.05 ns at 400 MHz); input/output delay
is 5% (0.125 ns). Clocks are ideal, external output loads are zero, and routed parasitics are absent. SRAMs
are blackboxes: this flow does not characterize macro access timing. The
reported setup path runs between adjacent array cells. Do not infer a routed
frequency guarantee from its small positive margin.

The historical tensor-unit test wrapper zeroed dispatch fields that its unit
harness did not drive, including shared-memory A selection and CTA metadata.
That specialization merged signals whose activity differs in the integrated
workload. The final `tcu_physical` target instead exposes complete `dispatch_t`
and `commit_t` payloads and uses the workload's enabled scalar-F/DXA configuration.
A second check exposed an actual FEDP2K mask-width bug: the mask retained
`TCU_TC_K` sizing while arithmetic doubled to `TCU_WG_FEDP_K`. Yosys treated
upper-lane selects as undefined and removed four of eight FP16 products per
dot product. Verilator's undefined-select behavior had masked this in workload
simulation. The mask now covers the complete datapath; disabled lane masking
also supplies an all-ones mask, and DSM uses the matching operand width.
The synthesis regression fails before this correction and passes afterward.
An actual M=1/K=64 capture also shows nonzero product-significand switching
in all eight lanes, including the restored upper four; counts are archived.
Ten exact single-lane, upper-half and all-lane cases pass with `LANE_MASK=0`,
the measured workload mode. Pipeline latency is unchanged. An exploratory
`LANE_MASK=1` random unit test stopped at a 2-ULP difference against its 1-ULP
limit; the identical failure was reproduced with the original RTL in an
isolated build, confirming it predates the mask correction. No tolerance was
relaxed. Both logs and the original source snapshots are retained in the archive.
This diagnostic is outside the accepted workload/mode validation. A draft test that held
sparse masks continuously also did not follow the masked unit harness's
pulse-mask protocol; it is not used to validate the final unmasked datapath.

The corrected complete baseline is **14,454.452 µm² per core**. Diagnostic
results from the specialized wrapper (8,987.841 µm²) or the complete wrapper
before the mask fix (9,533.075 µm²) are not used in the final comparison.

The earlier CMU area table also charged 16-KiB local memory per core, while
the final workload uses 32 KiB. Its historical 262,174 µm² total must not be
combined with the final configuration without this capacity correction.

## Activity and energy method

The activity workload is the integrated RTL single-launch fused MLP
`H=A[M,K]B[K,64]; P=FP16(ReLU(H)); Y=P[M,64]W[64,64]`. All ten shapes from the
performance study are used. Activity covers the start pulse through busy
deassertion, including simulator boundary cycles beyond PERF's cycle
counter (the exact duration is recorded per run). A separate initialized, clock-running 1,024-cycle interval before
launch measures idle. CPU-reference validation still runs in each process.

`POWER_TRACE` enables measurement-only RAM counters and trace finalization.
`TRACING_ALL` enables library pipeline/FIFO state for these builds; ordinary
library trace defaults remain unchanged. RAM writes are charged as full
bank-word accesses even when byte masks are partial. Idle captures must have
zero RAM writes. CMU SRAM access counts are checked against the known
block schedule, not inferred from off-chip traffic.

Yosys register identities are preserved across mapping. The power preparation
step changes only identifiers and adds wire aliases, checks graph preservation,
and transfers measured state activity to the corresponding Q/QN output with
explicit polarity handling. No combinational logic or register is inserted.
The write-first, unmasked FIFO RAM branches are mapped explicitly to the
equivalent module-scope simulation RAM, preserving word and bit indices.
The size-two elastic-buffer branch also has an explicit correspondence for
sv2v's two anonymous `genblk1` scopes, which Verilator omits.
Other named RTL nets are matched by hierarchy; remaining combinational activity
is propagated by OpenSTA. Activity coverage, exact windows and provenance are
retained with each result. Direct sequential coverage is 47,281/47,283 bits
for CMU and 12,865/12,871 for each tensor unit. The remaining two/six bits
are Yosys-generated FIFO read-address registers (`ram$rdreg`), whose activity
is propagated rather than directly annotated; they are not assumed inactive.
All named register bits are measured. Unconverged power reports are rejected.

OpenSTA 3.2.0 at source commit
`97072f9b0b7064b3a764f150d4242859e5322930` is required for the accepted
power run: the tested 2.7 and 3.1 readers annotate only top-level pins from
these NET records. The timing result is also checked with the power analyzer.
Power uses ASAP7 RVT TT at 0.7 V and 25 °C. RTL activity does not include
mapped-gate glitches, clock-tree insertion, routed wire capacitance or physical
power-management states.

Memory access energy uses the unscaled **CACTI 22-nm HP, 0.8 V, 300 K** proxy
with ECC disabled. It covers operand SRAM, accumulator SRAM, architectural
register-file banks and local-memory banks. CACTI's modeled access time is
not substituted into the simulator. Memory and logic models have different
technology/voltage assumptions; any combined number is explicitly an
illustrative mixed-node component estimate, not whole-system energy.

The exact per-bank proxy costs are below; leakage includes gate leakage.
Read/write energy is per enabled bank-word access, not per scalar operand.

| Bank | Geometry (bits × words) | Read, pJ | Write, pJ | Leakage, mW |
|---|---:|---:|---:|---:|
| CMU operand | 256 × 512 | 4.8790 | 7.3218 | 1.383184 |
| CMU accumulator | 512 × 512 | 12.5506 | 29.4682 | 3.385957 |
| Register file | 256 × 64 | 2.6055 | 3.6092 | 0.259632 |
| Local memory | 32 × 1024 | 0.9079 | 0.7283 | 0.385624 |

The simulator retains the final performance study's one-DRAM-tick-per-core-tick
setting. At 400 MHz, both time axes are normalized together. This is not a
claim of fixed-speed physical HBM2 operation. Device-launch time is
`activity_cycles / 400` microseconds, and energy in nJ is power in mW times
microseconds. Idle-subtracted energy uses the same duration and the captured
initialized idle state; total launch energy is also reported.

## Reproduction and evidence

The checked-in scripts are `ci/cmu_physical_synth.py`,
`ci/cmu_power_activity.py`, `ci/cmu_power_prepare.py`,
`ci/cmu_power_saif.py`, `ci/cmu_power_analyze.py`, `ci/cmu_power_memory.py`,
`ci/cmu_power_report.py`, `ci/cmu_physical_report.py`,
`ci/cmu_physical_archive.py` and `ci/cmu_physical_verify.py`.
Use separate fresh configured build directories for CMU, WGMMA and synthesis.
Pin the synthesis tools to the toolchain release in `VERSION`; the recorded
release resolves to `8a50bcea3ea2a9178a8175333b79e1befbc05fc1`.

```sh
../configure --xlen=32 --tooldir=/absolute/path/to/runtime-tools
python3 ../ci/cmu_physical_synth.py --tools=/absolute/path/to/eda-tools --output=physical
THREADS=4 python3 ../ci/cmu_power_activity.py --backend=cmu --cores=4 --clock-mhz=400 --output=activity
# Run the same activity command with --backend=wgmma in its separate build.
python3 ../ci/cmu_power_memory.py --cacti=/absolute/path/to/cacti --output=memory
```

After synthesis, prepare each power netlist from its pre- and post-mapping
JSON. This example is run from the source root; substitute fresh build paths.
Repeat for `tcu_physical` / `VX_tcu_physical_top` with a separate output.

```sh
python3 ci/cmu_power_prepare.py \
  --pre-json BUILD/hw/syn/yosys/physical_cmu_core_VX_cmu_core_top/out/VX_cmu_core_top.json \
  --mapped-json BUILD/hw/syn/yosys/physical_cmu_core_VX_cmu_core_top/out/VX_cmu_core_top_mapped.json \
  --yosys /absolute/path/to/eda-tools/yosys/bin/yosys --output prepared-cmu
python3 ci/cmu_power_analyze.py --activity CMU_BUILD/activity \
  --prepared prepared-cmu --sdc BUILD/physical/cmu_core/clock.sdc \
  --liberty BUILD/hw/syn/libs/asap7/lib/asap7_rvt_tt.lib \
  --sta /absolute/path/to/OpenSTA-3.2/sta --output power-cmu
# Repeat analysis for WGMMA activity, prepared-tcu and tcu_physical/clock.sdc.
python3 ci/cmu_power_report.py --cmu-analysis power-cmu --wgmma-analysis power-wgmma \
  --cmu-activity CMU_BUILD/activity --wgmma-activity WGMMA_BUILD/activity \
  --memory MEMORY_BUILD/memory --output RESULTS
python3 ci/cmu_physical_report.py --synthesis BUILD/physical \
  --cmu-activity CMU_BUILD/activity --wgmma-activity WGMMA_BUILD/activity \
  --simx-results docs/results/cmu_decode_scaling/results.csv --output RESULTS
```

The checked-in [physical evidence](../results/cmu_physical/) contains compact
CSV/JSON tables, figures and `evidence.tar.gz`. The archive includes mapped
netlists and their preparation inputs, filtered per-instance SAIF, raw power
and timing reports, clock constraints, library, access counters, workload logs,
source diffs/hashes, CACTI configurations and validation logs. Full-chip raw
SAIF files are not duplicated in Git; their checksums and exact capture commands
are retained. The filtered SAIF files suffice to replay the accepted power
calculations. Every archive member has a SHA256 checksum. Independent replay from the
archived inputs reproduces one CMU and one TFR launch power report and both
400 MHz setup margins; all 22 published energy rows are regenerated from
archived raw power reports and access counters.

```sh
# Regenerate all 22 energy rows and verify archive/timing evidence without EDA tools:
python3 ci/cmu_physical_verify.py docs/results/cmu_physical
# Also replay one archived launch for each backend with the recorded analyzer:
python3 ci/cmu_physical_verify.py docs/results/cmu_physical --sta /absolute/path/to/OpenSTA-3.2/sta
```

`cmu_physical_archive.py --help` lists all inputs for rebuilding the evidence
package. `cmu_physical_report.py` needs Matplotlib and NumPy; aggregation and
archive verification need only Python's standard library. The archive records
the pre-commit revision plus source diffs and new source files intentionally.

The CMU inter-COMPUTE gaps and non-overlapping C stores are retained as
measured architectural costs. They are optimization opportunities, not
missing functionality. Changing those costs would require RTL/SimX changes
and refreshed performance results; timing closure here does not alter them.

### Analysis-tool installation

The runtime toolchain is unchanged. The additional power analyzer is a
separate analysis dependency because the pinned OpenSTA 3.1.0 reader cannot
annotate these internal SAIF NET records. Build OpenSTA commit
`97072f9b0b7064b3a764f150d4242859e5322930` from
`https://github.com/The-OpenROAD-Project/OpenSTA`, with CMake 3.28+, a C++20
compiler, Flex, Bison, Tcl 8.6 development headers, SWIG, Eigen3 and CUDD.
Set `CUDD_DIR` when configuring CMake; the build used `-DBUILD_TESTS=OFF`.
Record `sta -version` and the source commit together. Do not substitute an
older reader merely because it accepts `read_saif`: the scripts reject a
reader that annotates only external pins.

CACTI is built from HewlettPackard/cacti commit
`1ffd8dfb10303d306ecd8d215320aea07651e878` with its normal `make` target.
`cmu_power_memory.py` generates all four RAM configurations from `cache.cfg`;
the exact inputs and logs are retained in the evidence archive.

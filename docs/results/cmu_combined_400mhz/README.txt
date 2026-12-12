400 MHz combined CMU physical study

Start with presentation_summary.txt and presentation_values.csv. The order is four-unit WGMMA/TFR baseline, original CMU, optimized CMU. The presentation itself was not edited.

Primary tables:
  comparison_area_timing.csv      Three designs; logic and SRAM area proxies separately labeled.
  critical_paths.csv              Worst setup path, endpoints, arrival/required times, and constraints.
  presentation_values.csv         Ten shapes; exact cycles, powers, gross/idle-subtracted energies and separate memory proxies.
  logic_power_energy.csv          33 rows, including initialized idle for each design.
  memory_access_counts.csv        Updated per-memory read/write/bank counts.
  memory_energy_proxy.csv         Separate access/leakage energy proxies.
  comparison_power_energy.csv     Complete three-way comparison, without mixed-technology energy totals.
  comparison_rtl_simx_parity.csv  All three designs; 30 exact-instruction and <=5% cycle checks.
  rtl_simx_parity.csv             Legacy optimized/baseline 20-row table used by the evidence verifier.

Evidence:
  activity-optimized/             Fresh whole-launch and initialized-idle RTL logs, RAM counters, complete raw SAIF.gz captures, config stamp and hashed manifest.
  simx-optimized/                 Fresh numerical/cycle results for all ten optimized shapes.
  synthesis-optimized/cmu_core/   Raw synthesis, area, timing, setup coverage and constraint reports.
  prepared-final/                New optimized power netlist and mapping records, electrically equivalent to the new synthesis graph.
  power-optimized/               All eleven converged optimized power reports, annotations and mapped SAIFs.
  independent-power-probe/        Independent 1/64 power run for exact cross-check against the sweep.
  baseline/                      SHA256-verified original evidence extracted for aggregation, including all four TFR units and CACTI inputs/reports.
  baseline-published/            Unchanged original study, including its independently verified 402-file archive.
  evidence.tar.gz + evidence.json Compact replay archive and SHA256; includes both optimized CMU and all-four baseline power records.
  validation/                    Feature exercise, mapped-state retention, numerical parity, netlist identity, tool hashes, dependency logs, replay and verification records.
  workload-binaries/             Compiled RTL/SimX kernels with matching SHA256.

Reproduction:
  python3 verify_results.py
  python3 verify_results.py --eda-evidence
  python3 verify_results.py --sta /absolute/path/to/recorded/OpenSTA/sta
The first command checks the entire directory checksum manifest, accounting equations, all four baseline units, parity and the independent power replay. The second also regenerates the archived 22-row optimized/baseline table without EDA tools. The third additionally reruns one launch per backend with OpenSTA.

To rerun synthesis and captures, use a fresh clone/worktree of advaitParanjpe/cs254-project. Fetch source.bundle into that clone and check out 02788f36fd44e7cf264c81ececef307adbc1bd2c; the bundle has prerequisite 5a5951287. Apply source.diff, then overlay source-snapshot/ onto the fresh source tree to include the new measurement scripts. The source snapshot supplements the repository; initialize the pinned Git submodules. Set RUNTIME_TOOLS, EDA_TOOLS, POWER_STA, OPENSTA_SOURCE and CACTI_SOURCE to the recorded versions, provide CMake on PATH, and run reproduce.sh from that new source root. It requires new build/output directory names. Tool paths, hashes, commands, release revision and native dependency versions are recorded in commands.txt, validation/, and the synthesis/power manifests.

The original baseline activities are reused only after checksum verification, table regeneration and independent power/timing replay. The optimized netlist, workloads, captures and power are fresh. Two independent optimized syntheses produced the same mapped-netlist hash. The 2.5 ns clock, 0.05 ns uncertainty, 0.125 ns I/O delays and combinational ABC mapping procedure were retained.

Power/energy boundaries: whole RTL launch, from start through busy deassertion; use activity_cycles, which differs from PERF cycles by 3-5 cycles across the evidence. Initialized idle is 1024 cycles. Gross logic energy is average logic power times launch duration; idle-subtracted energy subtracts the corresponding initialized-idle power over that same duration and is never substituted for gross energy. All four installed baseline units are counted, including inactive units.

Logic is pre-layout ASAP7 RVT TT at 0.7 V, 25 C. Memory energy is a separate unscaled CACTI 22 nm HP, 0.8 V, 300 K proxy; it includes access and leakage for all installed banks, including RF. SRAM area uses the established 0.1 um^2/bit + 100 um^2/macro formula, without port penalties. SRAM timing is blackboxed. Logic-plus-SRAM area totals are arithmetic sums of estimates, not placed-and-routed area.

CPU logic, caches, shared DXA/socket logic, external DRAM and host transfers are excluded. Physical clock trees, routed parasitics and gate-delay glitches are absent. Hardware epilogue logic is included in optimized CMU; scalar activation arithmetic in original CMU/baseline occurs in excluded CPU logic. H/P validation exports remain timed. These results do not establish whole-system energy, SRAM timing closure, silicon frequency, or a fixed-speed HBM model.

The legacy power_energy.csv/json retain the existing verifier's 22-row schema, including explicitly named mixed_node_component fields. Use the separated primary tables above for presentation; no mixed-technology energy total is promoted as a physical measurement.

Known study/setup issues and optional work are described in scope-and-issues.txt. Individual-optimization physical ablations were not run; the required all-three-combined sweep is the primary deliverable. Failed dependency/setup attempts are preserved and are distinct from successful measured runs.

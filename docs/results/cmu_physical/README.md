# Integrated physical evaluation evidence

See [the study](../../proposals/cmu_physical.md) for configuration, interpretation,
limitations and full reproduction commands, and [the report/slide contribution](../../proposals/cmu_physical_contribution.md)
for material to integrate into the joint deliverables.

- `area_timing.csv`: per-unit and aggregate logic area, dedicated/local SRAM
  proxy area and 400 MHz setup slack.
- `power_energy.csv` / `.json`: ten launches and one initialized idle capture
  for each backend. Baseline values sum all four independently exercised TCUs.
- `rtl_simx_parity.csv`: refreshed processor RTL captures versus the matched
  four-core SimX records in the original decode/scaling study; 5% limit unchanged.
- `physical-costs.svg` / `.png`: active logic power and separate logic/memory
  energy panels.
- `evidence.tar.gz` / `evidence.json`: replayable mapped SAIF, netlists, reports,
  constraints, library, access counters, workload/validation logs and source/tool
  provenance, with archive and per-file SHA256 checksums.

`logic_total_mw` includes internal, switching and leakage power. Its duration
is the entire measured launch, including accelerator idle periods within the
launch. `logic_energy_nj` is gross launch energy; `logic_above_idle_nj` subtracts
the separately measured initialized-idle logic power over that same duration.
It does not subtract memory idle energy.

The `cmu_spad_*`, `cmu_acc_*`, `gpr_*` and `lmem_*` columns contain enabled bank
read/write counts, bank inventory, access energy and leakage energy.
`memory_proxy_nj` includes memory access and leakage. `mixed_node_component_nj`
and `_mw` add the ASAP7 logic estimate to the unscaled CACTI 22-nm memory proxy.
They are illustrative mixed-node component estimates, not whole-chip results.
CPU logic, caches, shared DXA/socket logic, external DRAM and host transfers
and measurement-only counters/monitors are excluded. Timing is pre-layout component setup with ideal clocks and
blackboxed SRAM timing.

Audit without EDA tools from the repository root:

```sh
python3 ci/cmu_physical_verify.py docs/results/cmu_physical
```

Add `--sta /absolute/path/to/OpenSTA-3.2/sta` to replay one launch per backend.
Use the exact analyzer revision recorded in the study. Full-chip source SAIFs
are not stored in Git; their hashes and capture commands are in the archive.
All filtered mapped SAIFs needed for accepted power replay are included.

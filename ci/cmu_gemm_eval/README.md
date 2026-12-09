# Large-GEMM evaluation scripts (cmu_design.md §8)

These scripts produce the baseline cycle counts, the unit's preliminary
equal-MAC sweep, area and timing, and the 256³ GEMM energy in
[cmu_design.md](../../docs/proposals/cmu_design.md) §8, §8.5–8.7. Their
compact results are in
[docs/results/cmu_gemm_eval](../../docs/results/cmu_gemm_eval/).

## Paths and clock

Every script sources [env.sh](env.sh). Override its variables in the
environment:

| variable | default | what |
|---|---|---|
| `P8_TREE` | this repository | source tree |
| `P8_UNIT` | `$P8_TREE/build_unit` | build for unit tests and synthesis |
| `P8_SYN` | `$P8_UNIT/hw/syn/yosys` | synthesis builds |
| `P8_OUT` | `$P8_TREE/build_eval` | run logs and traces |
| `P8_LOGS` | `$P8_OUT/logs` | run logs, one directory per `LOGSET` |
| `P8_TRACES` | `$P8_OUT/power_traces` | port traces, several GB |
| `P8_MHZ` | 400 | core clock for synthesis, replay and energy |
| `TOOLDIR` | `$HOME/tools` | `verilator/`, `sta/`, `yosys/`, `sv2v/` |

The committed §8 results are at 400 MHz (`P8_MHZ=400`, `MEM_CLOCK_RATIO=0.4`,
§4). The earlier 375 MHz set is kept beside them for reference.

`P8_UNIT` is an ordinary build directory (`../configure --xlen=32
--tooldir=$TOOLDIR`). Unit tests are built there after copying the test's
`Makefile` into `hw/unittest/<test>/`; the ASAP7 libraries are installed
into `hw/syn/libs/asap7/` by the synthesis flow.

## Everything at once

```bash
tmux new-session -d -s eval "P8_MHZ=400 ci/cmu_gemm_eval/run_all.sh"
tmux new-window -t eval "ci/cmu_gemm_eval/power/memguard.sh 900"
```

`run_all.sh` runs every step below in four lanes (synthesis, Hopper-style
baselines then the unit's runs, Volta-style baselines, power), most of a day
in all. `MEM_CLOCK_RATIO` defaults to `P8_MHZ / 1000` and `ABC_COMB_DCH` to 1.
The unit's DXA read latency L per size comes from the Hopper-style runs: a
96-line transfer takes about 13 L + 12 cycles (§8.5). Each stage leaves a
marker in `$P8_OUT/state` and a log in `$P8_OUT/run_all/`; rerunning skips
finished stages. Then `collect.sh $P8_MHZ` copies the results into the repo.

## Performance (SimX, RTL)

| script | what |
|---|---|
| `final_baselines.sh hopper\|volta` | final baselines (§8): queue 8, B prefetch, tuned kernel; `MEM_CLOCK_RATIO=0.4` for a 400 MHz core against 1 GHz HBM2 |
| `tuned.sh <size> [perf class] [-D flags]` | one tuned-kernel run (§8.2) |
| `tuned_parity.sh`, `dbg_parity.sh` | SimX/RTL parity of the tuned kernel on one core (§8.2) |
| `cmu_gemm_sweep.sh [jobs]` | whole GEMMs through the unit's RTL with the DXA model (§8.5); `BASE_LATS="256:L 512:L 1024:L"` sets the baseline's latency per size |
| `summarize.py` | `summary.csv` for a `LOGSET` |

`common.sh` holds the build and run helpers. Builds go to
`$P8_TREE/build_<name>`, logs to `$P8_LOGS/<LOGSET>/<name>`.

## Area and timing (§8.6)

```bash
ABC_COMB_DCH=1 ./area.sh 400 cmu cmu_pe cmu_cmd tcu_hopper tcu_hopper_bhf
python3 area_tree.py $P8_SYN/<build>/reports/stat_lib.rpt   # area by module (hierarchical runs)
```

`ABC_COMB_DCH=1` is how the unit closes at 400 MHz
([cmu_physical.md](../../docs/proposals/cmu_physical.md)).

## Energy (§8.7)

Gate-level replay of each design's RTL port traces into its mapped netlist,
OpenSTA power, and CACTI 7 for the SRAMs, register file and L2. With
`P8_MHZ` set, in this order:

```bash
cd power
# 1. traces
./cmu_trace_run.sh 256 <L>                # CMU at the baseline's L: port.trc, pe/, run.log
./tcu_trace_run.sh tfr 256                # Hopper-style, TFR (build and logs hopper_pwr_tfr_m<ratio>)
./tcu_trace_run.sh bhf 256                # Hopper-style, HardFloat dot products
# 2. replay and power (needs the area.sh builds at $P8_MHZ)
./pe_power.sh $P8_TRACES/cmu_256/pe c256 5
./top_power.sh $P8_TRACES/cmu_256/port.trc c256
PAR=2 ./tcu_power.sh tcu_hopper_f${P8_MHZ}_VX_tcu_unit_top $P8_TRACES/tfr_256 tfr256
PAR=2 ./tcu_power.sh tcu_hopper_bhf_f${P8_MHZ}_VX_tcu_unit_top $P8_TRACES/bhf_256 bhf256
# 3. idle power: idle_trace.py turns a real trace into 20,000 cycles of
#    reset and idle; idle_power.sh replays it with the same binary into
#    pe_idle/, top_idle/ and tcu_idle/ of each build (usage in each script)
# 4. table
python3 energy.py energy_256.csv
```

The SimX logs that `energy.py` reads come from `final_baselines.sh hopper`
with `MEM_CLOCK_RATIO=$P8_MHZ/1000` (`LOGSET=v30hbm`).

Other files in `power/`:

- `gen_tb.py`: testbench that drives a trace into a netlist and checks every
  output on every cycle.
- `sim_cells.py`: edge-triggered model of ASAP7's `DFFHQNx1`; Verilator
  5.050 lets data through the UDP flop on its capturing edge.
- `shorten_ids.py`: shortens net names in the tensor-unit netlist.
- `cacti_run.py`, `cacti/`: CACTI 7 inputs and `cacti.csv` (energy per
  access, leakage).
- `memguard.sh`: kills the largest Verilator/Yosys process when memory runs
  low.
- `tcu_tracer.sv`, `cmu_pe_tracer.sv`: port tracers bound into the RTL.

## Reproduce the energy table from the committed results

```bash
R=docs/results/cmu_gemm_eval
P8_SYN=$R/syn P8_LOGS=$R/logs P8_TRACES=$R/traces \
  python3 ci/cmu_gemm_eval/power/energy.py /tmp/energy_256.csv
cmp /tmp/energy_256.csv $R/energy_256.csv
```

`collect.sh [MHz...]` copies new results into `docs/results/cmu_gemm_eval`
with that layout.

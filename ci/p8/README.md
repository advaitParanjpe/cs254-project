# Validating Person A's progress (CS254A Project 8)

This branch (`person-a/array`) holds Person A's work: the register-file
counters, the Vortex v3.0 baselines, the tuned Hopper-style baseline with its
two hardware changes, and the processing element (PE) of the cluster matrix
unit. The steps below rebuild everything and reproduce the numbers in the
progress report. All results are in the design note,
[docs/proposals/cmu_design.md](../../docs/proposals/cmu_design.md).

## 1. Setup

```sh
git clone --recursive -b person-a/array https://github.com/advaitParanjpe/cs254-project.git
cd cs254-project
```

Install the system dependencies and the prebuilt Vortex v3.0 toolchain as in
the main [README](../../README.md) ("Install system dependencies", "Configure
your build folder", "Install prebuilt toolchain"). The scripts expect the
toolchain in `$HOME/tools`; set `TOOLDIR=<path>` otherwise. Each script
configures and builds its own folder, `build_p8_<name>` at the repository
root, and writes one log per run to `build_p8_<name>/p8-logs/`.

## 2. Quick check (under an hour)

```sh
# Tuned Hopper-style baseline and the stock one, 256^3
PERFS="1 11" ci/p8/baselines.sh hopper 256
PERFS=1      ci/p8/baselines.sh hopper-stock 256

# PE unit test (uses the build folder made above)
make -C build_p8_hopper/hw/unittest/cmu_pe run

# Tables from the logs
python3 ci/p8/summarize.py

# SimX vs. RTL cycles for the tuned kernel on one core, prefetch off/1/2
ci/p8/parity.sh
```

Expected:

| check | expected result |
|---|---|
| tuned Hopper-style, 256³ | 183,222 cycles, 35.8% MAC utilization, PASSED |
| stock Hopper-style, 256³ | 2,807,432 cycles, 2.3% MAC utilization, PASSED |
| PE unit test | four `PASS:` lines: 52,768,000 model triples against the `fmaf` reference, directed timing, 11,830,400 RTL triples, 14,830,412 cycles with RTL = model |
| parity, prefetch off | SimX 57,236, rtlsim 60,227 cycles (−5.0%) |
| parity, depth 1 | SimX 41,158, rtlsim 43,026 cycles (−4.3%) |
| parity, depth 2 | SimX 39,558, rtlsim 40,734 cycles (−2.9%) |

Every run checks its output against a CPU reference and prints `PASSED!`.

## 3. Full baselines (several hours)

```sh
ci/p8/baselines.sh hopper          # 256^3, 512^3, 1K^3, counter classes 1 7 11 16
ci/p8/baselines.sh volta           # counter classes 1 7 11
ci/p8/baselines.sh hopper-stock    # optional: v3.0 defaults, stock kernels
ci/p8/baselines.sh volta-stock
python3 ci/p8/summarize.py
```

Runs take from about a minute (256³) to one or two hours (1K³) each; `RESUME=1`
skips the ones already passed, so a sweep can be restarted after an
interruption. Expected MAC utilization (cycles):

| design | 256³ | 512³ | 1K³ |
|---|---|---|---|
| Volta-style, stock kernel, dispatch queue 8 | 5.2% (1,259,942) | 5.2% (10,036,388) | 4.9% (85,067,610) |
| Hopper-style, tuned kernel, frozen baseline | 35.8% (183,222) | 46.4% (1,131,106) | 49.3% (8,502,836) |
| Hopper-style, stock kernel, v3.0 defaults | 2.3% (2,807,432) | 2.3% (22,890,063) | 2.0% (208,462,638) |
| Volta-style, stock kernel, v3.0 defaults | 4.1% (1,595,920) | 4.2% (12,536,484) | 4.2% (99,963,534) |

Per thousand MACs at 1K³ (`summarize.py`, tensor-unit share in parentheses):

| design | register reads | register writes | kernel instructions |
|---|---|---|---|
| Volta-style, stock kernel | 649 (94) | 331 (31) | 336 |
| Hopper-style, stock kernel | 62 (18) | 37 (16) | 31 |
| Hopper-style, tuned kernel | 21 (17) | 18 (16) | 3.7 |

## 4. Where the work is

| item | files |
|---|---|
| register-file and kernel-instruction counters | `sim/simx/{opc_unit,operands,core,csr_unit,sequencer,instr_trace}.*`, `sw/runtime/common/perf.cpp`, `VX_types.toml` (CSRs `0xB06`–`0xB0A`) |
| tuned Hopper-style kernel | `tests/regression/sgemm_tcu_wg_tuned/` |
| dispatch queue 8 | existing parameter `VX_CFG_DISPATCH_QUEUE_SIZE`, set by the scripts |
| 2-row B prefetch | `hw/rtl/tcu/VX_tcu_bbuf.sv`, `hw/rtl/VX_gpu_pkg.sv`, `sim/simx/tcu/tcu_{unit,tbuf}.*`; switches `VX_CFG_TCU_BPREFETCH_ENABLE` and `VX_CFG_TCU_BPREFETCH_DEPTH` in `VX_config.toml` (off by default = stock v3.0) |
| processing element | `hw/rtl/cmu/VX_cmu_pe.sv`, `hw/rtl/cmu/VX_cmu_fma.sv`, `sim/simx/cmu/cmu_pe.{h,cpp}`, `hw/unittest/cmu_pe/` |
| interface to Person B, datapath parameters | design note §3.4, `[cmu]` section of `VX_config.toml` |
| run scripts | `ci/p8/` (this folder) |

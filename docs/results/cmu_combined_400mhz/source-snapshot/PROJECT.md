# CS254A Project 8

Implement a cluster-level matrix unit on Vortex and compare it with the existing
tensor-core baseline. Follow [Virgo](https://arxiv.org/abs/2408.12073) closely;
record any necessary Vortex adaptations in the
[design draft](docs/proposals/cmu_person_b.md).

**Person A / Claude:** read the
[current handoff and remaining-work checklist](docs/proposals/cmu_person_a_handoff.md)
before continuing. It links the completed Person B integration/evaluation and
the completed physical-cost evaluation and remaining joint deliverables.

## Repository

- GitHub: https://github.com/advaitParanjpe/cs254-project (private).
- Vortex base: tag `v3.0`, commit `7fe19369587c087f902c3e2bc2add612aa910a95`.
- `main`: shared starting point; `person-b/cmu-command`: Person B's working branch.
- Original Vortex history, attribution, and Apache-2.0 license are retained.

Clone after receiving repository access:

```bash
git clone https://github.com/advaitParanjpe/cs254-project.git
cd cs254-project
git remote add upstream https://github.com/vortexgpgpu/vortex.git
git switch person-b/cmu-command
```

Person A can instead start a separate branch from `main` with
`git switch -c person-a/array`. Share changes through pull requests into `main`.
Coordinate edits to `VX_config.toml` and `VX_types.toml` together.

## Current implementation

| Component | Location | Status |
|---|---|---|
| Command front end | `hw/rtl/cmu/VX_cmu_cmd.sv` | ABI-2 descriptor FIFO, per-core counters and ordered backend completion |
| Block sequencer | `hw/rtl/cmu/VX_cmu_sequencer.sv` | Queued compute/store work; 16 blocks per default COMPUTE; tagged completion |
| Operand ingress | `hw/rtl/cmu/VX_cmu_operand_ingress.sv` | DXA write gating, A/B landing and slot protection |
| Datapath and C writer | `hw/rtl/cmu/VX_cmu_{datapath,cwriter}.sv` | Louis's array/SRAMs and posted output writes; connected through the socket CMU engine |
| Timing models | `sim/simx/cmu/` | Socket-integrated command, DXA operand, compute and memory-channel models |
| Unit/boundary tests | `hw/unittest/cmu_*` | Verilator/C++ parity, actual DXA writer, connected datapath and whole-GEMM unit harness |
| Sequencer/ingress contract | `docs/proposals/cmu_sequencer.md` | Matches Person A's §3.4 datapath draft |
| Socket integration | `docs/proposals/cmu_socket.md` | ABI-2 MMIO, DXA routing and cache visibility contract |
| Full-system regression | `tests/regression/cmu_gemm/`, `ci/testcases/cmu.yaml` | GEMM/GEMV, accumulation, slot reuse, CPU aliases and DXA readback |
| Fused MLP | `tests/regression/{cmu,tcu,wgmma}_fused/` | Matched single-launch CMU/WMMA/tuned-WGMMA workloads, shared CPU reference and parity/XRT cases |
| Fused comparison | `ci/cmu_fused_compare.py`, `ci/cmu_decode_report.py` | Ten decode/occupancy shapes on 2/4 cores, equal-MAC comparison at four cores, verified raw evidence and figures |
| Shared activation | `tests/regression/cmu_fused/activation.h` | Inline FP16 round-to-nearest-even conversion for all three device kernels; independent native-reference numerical test |
| Original command contract | `docs/proposals/cmu_person_b.md` | ABI-1 history and project ownership |

The [new contract](docs/proposals/cmu_sequencer.md) follows Person A's
128×64×64 stage, 64-KB operand SRAM and 32-KB accumulator. It documents the
adaptations from Virgo and the typed interfaces. The working tree now includes
socket/MMIO integration described in [ABI 2](docs/proposals/cmu_socket.md).
The [decode/scaling evaluation](docs/proposals/cmu_decode_scaling.md) records
comparative launch-cycle results. The [physical evaluation](docs/proposals/cmu_physical.md)
now supplies integrated component area, 400 MHz setup closure, active/idle
logic power and workload energy with separately labeled memory proxies.
[Evidence](docs/results/cmu_physical/) and
[report/slide contributions](docs/proposals/cmu_physical_contribution.md) are included.

The [completion contract](docs/proposals/cmu_sequencer.md#store-retirement-and-software-visibility)
defines STORE retirement as acceptance of all output writes. Software must
also synchronize visibility before consuming C. ABI-2 FENCE drains the CMU
write/read ordering path and synchronizes the issuing core cache. Other cores
must issue their own fence before consuming C; dirty aliases must be flushed
before handing output ownership to the CMU.

## Run the unit and boundary tests

Needs a native C++17 compiler, Python 3.11+, Make and Verilator. The validated
local setup uses GCC 13.3, Python 3.12 and Verilator 5.028. The tool directory
below must contain `verilator/bin/verilator`; change it for your installation.
The three control tests below do not need the RISC-V compiler or third-party
submodules.

```bash
mkdir -p build
cd build
../configure --xlen=32 --tooldir="$HOME/tools"
bash ci/test_cmu_cmd.sh
bash ci/test_cmu_sequencer.sh
bash ci/test_cmu_operand_ingress.sh
```

The C-writer and connected boundary tests cover posted STORE retirement,
backpressure, accumulator reuse, and delayed visibility in a test sink. The
boundary needs the pinned HardFloat and SoftFloat submodules. From the repo
root, initialize them once, then run the generated build targets:

```bash
git submodule update --init --recursive third_party/hardfloat third_party/softfloat
cd build
../configure
make -C ../third_party softfloat -j4
make -C hw/unittest/cmu_cwriter run THREADS=4 OBJCACHE=
make -C hw/unittest/cmu_boundary run THREADS=4 OBJCACHE=
```

These tests do not exercise a software visibility fence or a real core cache.

Run `../configure` from `build/` again after pulling changes, changing TOML
configuration, or adding build directories. Logs are in `build/cmu-results/`.
The ABI-2 command test compares 241,586 cycles across the four client counts.
The new sequencer and operand boundary compare 324,033 cycles per XLEN build,
validated at both 32 and 64 bits with exact RTL/C++ traces. These are component
and connected-boundary tests, not full-system performance measurements.

GitHub Actions workflows are not installed in this course repo. The inherited
workflow definitions remain in Vortex's upstream history; uploading active
workflow files requires additional GitHub permissions. Run the unit tests
locally using the commands above. Full-system CI will also need the upstream
toolchains and, for FPGA synthesis, a dedicated runner.

## Run the full-system CMU regression

Use the pinned v3.0.1 toolchain and initialized third-party dependencies. The
local installation is `../tools-v3.0.1`; keep it separate from older coursework
toolchains. XRT simulation also needs the `uuid-dev` headers. On this machine,
they are staged outside the system installation; export
`CPATH=/tmp/cmu-uuid/root/usr/include` and
`LIBRARY_PATH=/tmp/cmu-uuid/root/usr/lib/x86_64-linux-gnu` before the run. Install `pytest` and `PyYAML` in a Python virtual environment and
activate it before running:

```bash
mkdir -p build_cmu
cd build_cmu
../configure --xlen=32 --tooldir="$(realpath ../../tools-v3.0.1)"
OBJCACHE= VX_XLEN=32 python -m pytest ci -m cmu --strict-markers -v -s
```

`OBJCACHE=` disables Verilator's optional compiler cache when `ccache` is absent.
The catalog sets eight threads on each case; the loader does not inherit
`shape` from category defaults. Seventeen cases compare SimX and RTL retired
instructions exactly and cycles within 5%; six cases run through XRT
simulation. Three SimX-only fused cases check maximum dimensions and FP16 rounding.
The two/four-core cases rotate output ownership and validate every consumer using independent write-back L1 caches. See [socket validation](docs/proposals/cmu_socket.md#validation)
for results and coverage limits.

## Next work

1. Integrate the completed [decode/scaling study](docs/proposals/cmu_decode_scaling.md)
   into the joint report and presentation, preserving its resource and occupancy limits.
2. Integrate the completed [physical evaluation](docs/proposals/cmu_physical.md)
   and its report/slide contribution; preserve the pre-layout and mixed-node
   estimate boundaries. Optional datapath optimization remains future work.
3. Person B: profile stage/stall contributions to limited WGMMA scaling and
   follow up the legacy library-conversion timing drift documented in the study.
4. Keep full-system parity and XRT simulation checks passing as integration evolves.

### Person B remaining work estimate

The decode and equal-MAC sweep deliverable is complete. Remaining work is
interpretation and joint reporting using the completed performance and physical measurements:

| Work package | Deliverable | Estimated focused days |
|---|---|---:|
| Analysis and final deliverables | Figures, interpretation, joint report and presentation | 2–3 |

This is a planning estimate of **2–3 Person B working days**, not a measured
completion percentage or a deadline. Major parity/integration bugs could add
time. The matched baseline and Person A physical-cost deliverables are now
recorded with reproducible evidence; datapath optimization is optional future work. Multicore correctness tests alone do not constitute scaling or
performance results.

The project is being built fresh against Virgo. No tinyNPU code is included.

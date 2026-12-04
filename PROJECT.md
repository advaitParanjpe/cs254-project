# CS254A Project 8

Implement a cluster-level matrix unit on Vortex and compare it with the existing
tensor-core baseline. Follow [Virgo](https://arxiv.org/abs/2408.12073) closely;
record any necessary Vortex adaptations in the
[design draft](docs/proposals/cmu_person_b.md).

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
| Command front end | `hw/rtl/cmu/VX_cmu_cmd.sv` | Standalone ABI-1 prototype; not wired to the sequencer |
| Block sequencer | `hw/rtl/cmu/VX_cmu_sequencer.sv` | Queued compute/store work; 16 blocks per default COMPUTE; tagged completion |
| Operand ingress | `hw/rtl/cmu/VX_cmu_operand_ingress.sv` | DXA write gating, A/B landing and slot protection |
| Datapath and C writer | `hw/rtl/cmu/VX_cmu_{datapath,cwriter}.sv` | Louis's array/SRAMs and posted output writes; connected to ingress/sequencer in unit tests |
| Timing models | `sim/simx/cmu/` | Standalone edge models; not full SimX integration |
| Unit/boundary tests | `hw/unittest/cmu_*` | Verilator/C++ parity, actual DXA writer, connected datapath and whole-GEMM unit harness |
| Sequencer/ingress contract | `docs/proposals/cmu_sequencer.md` | Matches Person A's §3.4 datapath draft |
| Original command contract | `docs/proposals/cmu_person_b.md` | ABI-1 history and project ownership |

The [new contract](docs/proposals/cmu_sequencer.md) follows Person A's
128×64×64 stage, 64-KB operand SRAM and 32-KB accumulator. It documents the
adaptations from Virgo, the typed interfaces and the remaining socket/MMIO
work. No full-system GEMM, area, power or performance result has been produced
on Person B's branch.

The [completion contract](docs/proposals/cmu_sequencer.md#store-retirement-and-software-visibility)
defines STORE retirement as acceptance of all output writes. Software must
also synchronize visibility before consuming C. The required software
wait/fence and socket ordering/cache mechanism are not implemented yet;
ABI-1 FENCE and retirement polling alone do not provide that guarantee.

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
The command test compares 241,278 cycles across the four client counts.
The new sequencer and operand boundary compare 324,033 cycles per XLEN build,
validated at both 32 and 64 bits with exact RTL/C++ traces. These are component
and connected-boundary tests, not full-system performance measurements.

GitHub Actions workflows are not installed in this course repo. The inherited
workflow definitions remain in Vortex's upstream history; uploading active
workflow files requires additional GitHub permissions. Run the unit tests
locally using the commands above. Full-system CI will also need the upstream
toolchains and, for FPGA synthesis, a dedicated runner.

## Next work

1. Together: implement and verify the agreed store visibility contract at the
   socket, including core-cache and DXA consumers.
2. Person A: datapath follow-up and area/timing/power; the PE, array, SRAMs,
   C writer and tuned baseline are present on the combined branch.
3. Person B: queued command ABI, CMU DXA destination and socket/SimX integration,
   numerical GEMM, skinny/GEMV and fused kernels, then experiment sweeps.
4. Set up a separate Vortex v3.0 toolchain and recursive submodules before running
   full-system tests. Follow `docs/install_vortex.md` and the revision in `VERSION`.

The project is being built fresh against Virgo. No tinyNPU code is included.

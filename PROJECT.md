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
| Command front end | `hw/rtl/cmu/VX_cmu_cmd.sv` | Standalone RTL prototype |
| Command timing model | `sim/simx/cmu/` | Standalone C++; not integrated into SimX |
| Differential unit test | `hw/unittest/cmu_cmd/` | Verilator RTL/model comparison |
| Test sweep | `ci/test_cmu_cmd.sh` | 1, 2, 3 and 4 clients |
| Interface and ownership | `docs/proposals/cmu_person_b.md` | Draft; review with Person A |

The prototype's per-core descriptors and globally serialized commands are not
the final Virgo interface. Derive the next ABI from Virgo's command wrapper and
kernels, and support independent DMA/compute progress. No full-system GEMM,
area, power, or performance result has been produced.

## Run the command unit test

Needs a native C++17 compiler, Python 3.11+, Make and Verilator. The validated
local setup uses GCC 13.3, Python 3.12 and Verilator 5.028. The tool directory
below must contain `verilator/bin/verilator`; change it for your installation.
This standalone test does not need the RISC-V compiler or third-party submodules.

```bash
mkdir -p build
cd build
../configure --xlen=32 --tooldir="$HOME/tools"
bash ci/test_cmu_cmd.sh
```

Run `../configure` from `build/` again after pulling changes, changing TOML
configuration, or adding build directories. Logs are in `build/cmu-results/`.
The existing local test compared 241,278 cycles across the four client counts
with exact RTL/C++ agreement. This verifies the command block only.

GitHub Actions workflows are not installed in this course repo. The inherited
workflow definitions remain in Vortex's upstream history; uploading active
workflow files requires additional GitHub permissions. Run the unit tests
locally using the commands above. Full-system CI will also need the upstream
toolchains and, for FPGA synthesis, a dedicated runner.

## Next work

1. Together: pin the Virgo reference revision and agree command, array and
   shared-memory ports/timing. Use the paper's 16x16 FP16 array with FP32
   accumulation as the reference configuration.
2. Person A: PE, array, shared/accumulator memories, C writer, and baseline tuning.
3. Person B: command ABI revision, sequencer, memory boundary tests, socket/SimX
   integration, skinny/GEMV kernels and experiment sweeps.
4. Set up a separate Vortex v3.0 toolchain and recursive submodules before running
   full-system tests. Follow `docs/install_vortex.md` and the revision in `VERSION`.

The project is being built fresh against Virgo. No tinyNPU code is included.

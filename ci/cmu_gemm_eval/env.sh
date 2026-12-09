# Paths and clock shared by the evaluation scripts; sourced, not run.
# Override any variable in the environment.
#   P8_TREE    source tree (default: this repository)
#   P8_UNIT    build directory for unit tests and synthesis (default: $P8_TREE/build_unit)
#   P8_SYN     synthesis builds (default: $P8_UNIT/hw/syn/yosys)
#   P8_OUT     run logs and power traces (default: $P8_TREE/build_eval)
#   P8_LOGS    run logs (default: $P8_OUT/logs)
#   P8_TRACES  port traces for the gate-level replays, several GB (default: $P8_OUT/power_traces)
#   P8_MHZ     core clock in MHz for synthesis, replay and energy (default: 400)
#   TOOLDIR    toolchain prefix with verilator/, sta/, yosys/, sv2v/ (default: $HOME/tools)
EVAL=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
P8_TREE=$(cd "${P8_TREE:-$EVAL/../..}" && pwd -P)
P8_UNIT=${P8_UNIT:-$P8_TREE/build_unit}
P8_SYN=${P8_SYN:-$P8_UNIT/hw/syn/yosys}
P8_OUT=${P8_OUT:-$P8_TREE/build_eval}
P8_LOGS=${P8_LOGS:-$P8_OUT/logs}
P8_TRACES=${P8_TRACES:-$P8_OUT/power_traces}
P8_MHZ=${P8_MHZ:-400}
TOOLDIR=${TOOLDIR:-$HOME/tools}
export EVAL P8_TREE P8_UNIT P8_SYN P8_OUT P8_LOGS P8_TRACES P8_MHZ TOOLDIR

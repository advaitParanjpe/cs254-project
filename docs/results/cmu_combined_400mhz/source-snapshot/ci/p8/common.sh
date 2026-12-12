# Shared helpers for the CS254A Project 8 (Person A) runs.
# Each configuration builds in <repo>/build_p8_<name> (git-ignored) and logs
# to <build>/p8-logs/, one file per run: <driver>_<app>_<size>_p<class>.log.
# Configurations: docs/proposals/cmu_design.md section 4.

P8_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
W=$(cd "$P8_DIR/../.." && pwd -P)
TOOLDIR=${TOOLDIR:-$HOME/tools}

# Shared by every design (Virgo Table 2): one cluster, 8 warps x 8 threads,
# single-issue cores, 512 KB L2, fp16 in / fp32 out, perf counters on.
COMMON="-DVX_CFG_NUM_THREADS=8 -DVX_CFG_NUM_WARPS=8 -DVX_CFG_ISSUE_WIDTH=1 -DVX_CFG_L2_ENABLE -DVX_CFG_L2_SIZE=524288 -DVX_CFG_EXT_TCU_ENABLE -DITYPE=fp16 -DOTYPE=fp32 -DPERF_ENABLE"
# Frozen baseline hardware (cmu_design.md 8.2): dispatch queue 8 in every core.
QUEUE8="-DVX_CFG_DISPATCH_QUEUE_SIZE=8"
# Hopper-style: 4 cores x 64 MACs, 32 KB shared memory per core, DXA.
HOPPER="-DVX_CFG_NUM_CORES=4 -DVX_CFG_SOCKET_SIZE=4 -DVX_CFG_NUM_ICACHES=4 -DVX_CFG_NUM_DCACHES=4 -DVX_CFG_LMEM_LOG_SIZE=15 -DVX_CFG_TCU_FEDP2K -DVX_CFG_EXT_DXA_ENABLE"
# Volta-style: 8 cores x 32 MACs, 16 KB shared memory per core.
VOLTA="-DVX_CFG_NUM_CORES=8 -DVX_CFG_SOCKET_SIZE=4 -DVX_CFG_NUM_ICACHES=4 -DVX_CFG_NUM_DCACHES=4 -DVX_CFG_LMEM_LOG_SIZE=14"
# 2-row B prefetch in the tensor unit's tile buffer (frozen Hopper-style baseline).
PREFETCH="-DVX_CFG_TCU_BPREFETCH_ENABLE -DVX_CFG_TCU_BPREFETCH_DEPTH=2"
# Kernel flags: tuned kernel (32x64 CTA tile) and the stock WGMMA test.
TUNED="-DWGMMA_NRC=32 -DWGMMA_SS"
STOCK_WG="-DWGMMA_NRC=16 -DDXA_DOUBLE_BUFFER -DWGMMA_SS"

# Configure (again whenever VX_config.toml changed) and build the software.
setup_build() { # name
  B=$W/build_p8_$1
  L=$B/p8-logs
  mkdir -p "$B" "$L"
  cd "$B" || exit 1
  if [ ! -f config.mk ] || [ "$W/VX_config.toml" -nt sw/VX_config.h ]; then
    if ! "$W/configure" --xlen=32 --tooldir="$TOOLDIR" > "$L/configure.log" 2>&1; then
      echo "configure failed, see $L/configure.log"; exit 1
    fi
  fi
  if ! make -s software > "$L/build_sw.log" 2>&1; then
    echo "software build failed, see $L/build_sw.log"; exit 1
  fi
}

# One run: build the simulator for these configs, run the test, log it, and
# print cycles and the pass/fail line. RESUME=1 skips runs already passed.
run() { # driver app configs "size" perfclass
  local drv=$1 app=$2 cfg=$3 sz=$4 perf=$5
  local opts="-m$sz -n$sz -k$sz"
  local log=$L/${drv}_${app}_${sz}_p${perf}.log
  if [ -n "${RESUME:-}" ] && grep -q PASSED "$log" 2>/dev/null; then
    echo "skip  $drv $app ${sz}^3 class $perf (already passed)"
    return 0
  fi
  echo "[$(date +%T)] start $drv $app ${sz}^3 class $perf" >> "$L/progress.txt"
  export VORTEX_PROFILING=$perf
  make -C sw/runtime/stub > /dev/null 2>&1
  CONFIGS="$cfg" make -C "tests/regression/$app" "runtime-$drv" > "$log" 2>&1 \
    && OPTS="$opts" CONFIGS="$cfg" timeout "${RUN_TIMEOUT:-14400}" \
         make -C "tests/regression/$app" "run-$drv" >> "$log" 2>&1
  local rc=$?
  echo "[$(date +%T)] end   $drv $app ${sz}^3 class $perf exit=$rc" >> "$L/progress.txt"
  local cyc res
  cyc=$(grep -m1 "^PERF: instrs=" "$log" | sed 's/.*cycles=\([0-9]*\).*/\1/')
  res=$(grep -m1 -E "^PASSED!|^FAILED!" "$log")
  printf '%-7s %-20s %5s^3 class %-2s  cycles=%-12s %s\n' "$drv" "$app" "$sz" "$perf" "${cyc:-?}" "${res:-exit=$rc, see $log}"
}

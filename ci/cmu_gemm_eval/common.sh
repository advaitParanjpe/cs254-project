# Shared helpers for the baseline runs. Mirrors ci/blackbox.sh, but passes one
# fixed CONFIGS string per design, so every app of a design shares one
# SimX/rtlsim build. Builds go to $P8_TREE/build_<name>, logs to
# $P8_LOGS/<LOGSET>/<name> (env.sh).
source "$(dirname "${BASH_SOURCE[0]}")/env.sh"
W=$P8_TREE

setup_build() { # name
  B=$W/build_$1
  L=$P8_LOGS/${LOGSET:+$LOGSET/}$1
  mkdir -p "$B" "$L"
  cd "$B" || exit 1
  # configure once, and again whenever VX_config.toml changed since
  if [ ! -f config.mk ] || [ "$W/VX_config.toml" -nt sw/VX_config.h ]; then
    "$W/configure" --xlen=32 --tooldir="$TOOLDIR" > "$L/configure.log" 2>&1
  fi
  if ! make -s software > "$L/build_sw.log" 2>&1; then
    echo "[$(date +%T)] $1 software build FAILED" >> "$L/progress.txt"
    exit 1
  fi
}

run() { # driver app configs opts perfclass
  local drv=$1 app=$2 cfg=$3 opts=$4 perf=$5
  local tag=${opts// /}
  local log=$L/${drv}_${app}_${tag}_p${perf}.log
  if [ -n "${RESUME:-}" ] && grep -q PASSED "$log" 2>/dev/null; then
    echo "[$(date +%T)] skip  $drv $app $opts perf=$perf (already passed)" >> "$L/progress.txt"
    return 0
  fi
  echo "[$(date +%T)] start $drv $app $opts perf=$perf" >> "$L/progress.txt"
  export VORTEX_PROFILING=$perf
  make -C sw/runtime/stub > /dev/null 2>&1
  CONFIGS="$cfg" make -C "tests/regression/$app" "runtime-$drv" > "$log" 2>&1 \
    && OPTS="$opts" CONFIGS="$cfg" timeout 7200 make -C "tests/regression/$app" "run-$drv" >> "$log" 2>&1
  local rc=$?
  echo "[$(date +%T)] end   $drv $app $opts perf=$perf exit=$rc" >> "$L/progress.txt"
}

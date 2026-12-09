#!/bin/bash
# Kill the largest Verilator/Yosys/replay process when WSL's available memory
# drops below LIMIT MB (default 900), so a big build cannot take WSL down.
LIMIT=${1:-900}
while true; do
  a=$(free -m | awk '/Mem/{print $7}')
  if [ "$a" -lt "$LIMIT" ]; then
    p=$(ps -eo pid,rss,comm --sort=-rss | awk '$3 ~ /verilator_bin|yosys|Vtb|cc1plus/ {print $1; exit}')
    [ -n "$p" ] && { echo "$(date +%T) available $a MB: killed $(ps -o comm= -p $p) ($p)"; kill -9 "$p"; }
  fi
  sleep 2
done

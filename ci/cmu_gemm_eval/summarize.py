#!/usr/bin/env python3
"""Summarize the baseline logs into markdown tables and a CSV.

Each run is one (build, app, size); the perf classes are separate log files:
p1 core, p7 mem, p11 tcu (incl. GPR and kernel-instruction counters), p16 dxa.
"""
import csv
import os
import re
import sys
from pathlib import Path

# Logs under P8_LOGS (env.sh); LOGSET picks a subset (e.g. v30hbm), as the run scripts do.
_TREE = Path(os.environ.get("P8_TREE", Path(__file__).resolve().parents[2]))
_LOGS = Path(os.environ.get("P8_LOGS", Path(os.environ.get("P8_OUT", _TREE / "build_eval")) / "logs"))
LOGS = _LOGS / os.environ.get("LOGSET", "")
LMEM_ROW_BYTES = 32  # one tile-buffer read = one bank row (8 banks x 4 B at NT=8)

# build dir -> (cores, WGMMA mode, peak fp16 MACs per core, table)
BUILDS = {
    "hopper": (4, "SS", 64, "v2"),
    "volta":  (8, "",   32, "v2"),
    "hopperq8": (4, "SS", 64, "v2"),   # LOGSET=v30final: queue 8, tuned kernel
    "voltaq8":  (8, "",   32, "v2"),
    "hopperq8_m0.375": (4, "SS", 64, "v2"),   # LOGSET=v30hbm: same, 375 MHz core, 1 GHz HBM2
    "voltaq8_m0.375":  (8, "",   32, "v2"),
    "hopperq8_m0.4": (4, "SS", 64, "v2"),     # LOGSET=v30hbm: same, 400 MHz core (final)
    "voltaq8_m0.4":  (8, "",   32, "v2"),
    "4c":    (4, "RS", 64, "phase1"),
    "4c_ss":  (4, "SS", 64, "phase1"),
    "2c":     (2, "RS", 64, "phase1"),
    "2c_ss":  (2, "SS", 64, "phase1"),
    "1c":     (1, "RS", 64, "parity"),
}
NAME = re.compile(r"(?P<drv>simx|rtlsim)_(?P<app>sgemm2?_tcu(?:_wg_dxa|_wg_tuned)?)_-m(?P<m>\d+)-n(?P<n>\d+)-k(?P<k>\d+)_p(?P<p>\d+)\.log")
KERNEL = {"sgemm_tcu": "WMMA", "sgemm2_tcu": "WMMA, smem-staged",
          "sgemm_tcu_wg_tuned": "WGMMA-SS tuned + DXA"}


def grab(pattern, text, cast=int):
    m = re.search(pattern, text, re.M)
    return cast(m.group(1)) if m else None


def parse(path, row):
    text = path.read_text(errors="replace")
    perf = int(NAME.match(path.name).group("p"))
    row["passed"] = row.get("passed", True) and "PASSED!" in text
    if perf == 1:
        row["cycles"] = grab(r"^PERF: instrs=\d+, cycles=(\d+)", text)
        row["instrs"] = grab(r"^PERF: instrs=(\d+), cycles=", text)
        row["tcu_pct"] = grab(r"^PERF: inst_mix: .*tcu=(\d+)%", text)
    elif perf == 7:
        reqs = [int(x) for x in re.findall(r"lmem: reqs=(\d+)", text)]
        stalls = [int(x) for x in re.findall(r"lmem: reqs=\d+, bank_stalls=(\d+)", text)]
        row["lmem_reqs"] = sum(reqs) if reqs else None
        row["lmem_bank_stalls"] = sum(stalls) if stalls else None
        row["mem_reqs"] = grab(r"^PERF: memory: reqs=(\d+)", text)
    elif perf == 11:
        m = re.search(r"^PERF: tcu: total_tbuf_stalls=(\d+), total_tbuf_cache_hits=(\d+), total_lmem_reads=(\d+)"
                      r", total_gpr_reads=(\d+) \(tcu=(\d+)\), total_gpr_writes=(\d+) \(tcu=(\d+)\)"
                      r"(?:, total_kernel_instrs=(\d+))?", text, re.M)
        if m:
            g = m.groups()
            (row["tbuf_stalls"], row["tbuf_hits"], row["tcu_lmem_reads"], row["gpr_reads"],
             row["tcu_gpr_reads"], row["gpr_writes"], row["tcu_gpr_writes"]) = map(int, g[:7])
            row["kernel_instrs"] = int(g[7]) if g[7] else None
    elif perf == 16:
        m = re.search(r"^PERF: dxa: transfers=(\d+), gmem_reads=(\d+).*lmem_writes=(\d+), avg_gmem_lat=([\d.]+), noslot_stalls=(\d+)", text, re.M)
        if m:
            row["dxa_transfers"], row["dxa_gmem_reads"], row["dxa_lmem_writes"] = map(int, m.groups()[:3])
            row["dxa_gmem_lat"] = float(m.group(4))
            row["dxa_noslot_stalls"] = int(m.group(5))


def collect():
    rows = {}
    for build, (cores, mode, macs_per_core, table) in BUILDS.items():
        d = LOGS / build
        if not d.is_dir():
            continue
        for path in sorted(d.glob("*.log")):
            m = NAME.match(path.name)
            if not m:
                continue
            app = m.group("app")
            key = (build, m.group("drv"), app, int(m.group("m")), int(m.group("n")), int(m.group("k")))
            row = rows.setdefault(key, {
                "build": build, "table": table, "driver": m.group("drv"), "cores": cores,
                "peak_macs": macs_per_core * cores,
                "kernel": KERNEL.get(app, f"WGMMA-{mode}+DXA"),
                "M": key[3], "N": key[4], "K": key[5]})
            parse(path, row)
    for row in rows.values():
        macs = row["M"] * row["N"] * row["K"]
        row["macs"] = macs
        if row.get("cycles"):
            row["mac_util"] = macs / (row["cycles"] * row["peak_macs"])
        for k in ("gpr_reads", "gpr_writes", "tcu_gpr_reads", "tcu_gpr_writes", "lmem_reqs", "tcu_lmem_reads", "dxa_lmem_writes"):
            if row.get(k) is not None:
                row[k + "_per_kmac"] = 1000.0 * row[k] / macs
        if row.get("tcu_lmem_reads") and row["kernel"].startswith("WGMMA"):
            row["smem_read_mib"] = row["tcu_lmem_reads"] * LMEM_ROW_BYTES / 2**20
    return rows


def fmt(v, spec):
    return "—" if v is None else format(v, spec)


def print_table(rows, keys, title):
    print(f"### {title}\n")
    print("| cores | kernel | size | cycles | MAC util | kernel instrs | GPR rd / kMAC (TCU) | GPR wr / kMAC (TCU) "
          "| LMEM reqs, all / kMAC | TCU smem read MiB | DXA lmem wr / kMAC | pass |")
    print("|---|---|---|---|---|---|---|---|---|---|---|---|")
    for k in keys:
        r = rows[k]
        size = f"{r['M']}×{r['N']}×{r['K']}"
        print(f"| {r['cores']} | {r['kernel']} | {size} | {fmt(r.get('cycles'), ',')} | {fmt(r.get('mac_util'), '.1%')} "
              f"| {fmt(r.get('kernel_instrs'), ',')} "
              f"| {fmt(r.get('gpr_reads_per_kmac'), '.0f')} ({fmt(r.get('tcu_gpr_reads_per_kmac'), '.0f')}) "
              f"| {fmt(r.get('gpr_writes_per_kmac'), '.0f')} ({fmt(r.get('tcu_gpr_writes_per_kmac'), '.0f')}) "
              f"| {fmt(r.get('lmem_reqs_per_kmac'), '.0f')} | {fmt(r.get('smem_read_mib'), '.2f')} "
              f"| {fmt(r.get('dxa_lmem_writes_per_kmac'), '.0f')} | {'yes' if r.get('passed') else 'NO'} |")
    print()


def main():
    rows = collect()
    if not rows:
        sys.exit("no logs found")
    order = lambda k: (-rows[k]["cores"], rows[k]["kernel"], k[3])
    with open(LOGS / "summary.csv", "w", newline="") as f:
        cols = sorted({c for r in rows.values() for c in r})
        w = csv.DictWriter(f, fieldnames=cols)
        w.writeheader()
        for k in sorted(rows, key=order):
            w.writerow(rows[k])

    for table, title in (("v2", "Corrected baselines (Virgo Table 2 configuration)"),
                         ("phase1", "Phase 1 runs (ISSUE_WIDTH=2, shared L1, 1 MB L2)")):
        keys = sorted((k for k in rows if rows[k]["table"] == table and k[1] == "simx"), key=order)
        if keys:
            print_table(rows, keys, title)

    print("### SimX vs. rtlsim parity (1 core)\n")
    print("| kernel | size | SimX cycles | rtlsim cycles | gap | SimX instrs | rtlsim instrs |")
    print("|---|---|---|---|---|---|---|")
    par = [k for k in rows if rows[k]["table"] == "parity"]
    for kernel in sorted({rows[k]["kernel"] for k in par}):
        sx = next((rows[k] for k in par if k[1] == "simx" and rows[k]["kernel"] == kernel), None)
        rt = next((rows[k] for k in par if k[1] == "rtlsim" and rows[k]["kernel"] == kernel), None)
        if not sx:
            continue
        gap = (sx["cycles"] - rt["cycles"]) / rt["cycles"] if rt and rt.get("cycles") and sx.get("cycles") else None
        size = f"{sx['M']}×{sx['N']}×{sx['K']}"
        print(f"| {kernel} | {size} | {fmt(sx.get('cycles'), ',')} | {fmt(rt.get('cycles') if rt else None, ',')} "
              f"| {fmt(gap, '+.1%')} | {fmt(sx.get('instrs'), ',')} | {fmt(rt.get('instrs') if rt else None, ',')} |")


if __name__ == "__main__":
    main()

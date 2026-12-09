#!/usr/bin/env python3
"""Energy of one 256^3 fp16 GEMM, CMU socket vs Hopper-style socket (cmu_design.md 8.7).

Logic: gate-level power from OpenSTA with replayed SAIF (ASAP7 RVT TT, P8_MHZ):
  CMU       256 cells (pe_power.sh) + the rest of the unit (top_power.sh)
  baseline  4 tensor units, one per core (tcu_power.sh)
  energy = power x cycles / P8_MHZ; active = that minus the idle power
  (same netlist clocked with nothing to do, idle_power.sh) over the same time.
SRAM, register file and L2: accesses x CACTI 7 energy per access at 22 nm
  (cacti_run.py), scaled to 7 nm by DeepScaleTool's energy factor 0.11/0.30.
  CMU accesses: analytic, checked against the SRAM enables in the gate-level
  replay of the 128x64x64 GEMM. Baseline accesses: SimX counters.
Leakage is reported separately: logic from OpenSTA; SRAM from CACTI (22 nm, itrs-hp,
  not scaled), only the SRAMs that differ (register file and L2 are the same in both).
Not counted, in either design: the cores' pipelines and their other register
file traffic, L1 caches, DRAM.
Usage: energy.py [csv out]
Paths and clock come from the environment, as in env.sh: P8_TREE, P8_UNIT,
P8_SYN, P8_LOGS, P8_TRACES, P8_MHZ (default 400). The memory clock ratio of the
SimX logs is P8_MHZ / 1000 unless MEM_CLOCK_RATIO is set.
"""
import csv
import os
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENV = os.environ
MHZ = ENV.get("P8_MHZ", "400")
F_HZ = float(MHZ) * 1e6
RATIO = ENV.get("MEM_CLOCK_RATIO", f"{float(MHZ) / 1000:g}")
SCALE_7NM = 0.11 / 0.30          # DeepScaleTool energy, 22 nm -> 7 nm (65 nm = 1)
TREE = Path(ENV.get("P8_TREE", HERE.parents[2]))
OUT = Path(ENV.get("P8_OUT", TREE / "build_eval"))
SYN = Path(ENV.get("P8_SYN", Path(ENV.get("P8_UNIT", TREE / "build_unit")) / "hw/syn/yosys"))
LOGS_ROOT = Path(ENV.get("P8_LOGS", OUT / "logs"))
TRACES = Path(ENV.get("P8_TRACES", OUT / "power_traces"))
LOGS = LOGS_ROOT / ENV.get("P8_HBM_LOGSET", "v30hbm") / f"hopperq8_m{RATIO}"
PWR_LOGS = LOGS_ROOT / ENV.get("P8_PWR_LOGSET", "v30pwr")
SIZE = 256

PE = SYN / f"cmu_pe_f{MHZ}_VX_cmu_pe"
TOP = SYN / f"cmu_f{MHZ}_VX_cmu_boundary_top"
TCU = {"TFR": SYN / f"tcu_hopper_f{MHZ}_VX_tcu_unit_top",
       "HardFloat": SYN / f"tcu_hopper_bhf_f{MHZ}_VX_tcu_unit_top"}


def cacti():
    with open(HERE / "cacti/cacti.csv") as f:
        return {r["name"]: r for r in csv.DictReader(f)}


def rpt_total(path):
    """(internal, switching, leakage, total) W from an OpenSTA power.rpt, or None."""
    try:
        for line in open(path):
            if line.startswith("Total"):
                return tuple(float(x) for x in line.split()[1:5])
    except FileNotFoundError:
        return None
    return None


def summary(path):
    """Rows of a pe_power.sh / tcu_power.sh summary.csv, or None."""
    try:
        with open(path) as f:
            return [r for r in csv.DictReader(f) if r["total_W"]]
    except FileNotFoundError:
        return None


def perf(cls, pattern):
    text = open(LOGS / f"simx_sgemm_tcu_wg_tuned_-m{SIZE}-n{SIZE}-k{SIZE}_p{cls}.log").read()
    m = re.search(pattern, text)
    return int(m.group(1))


def rtlsim_cycles(kind):
    log = PWR_LOGS / f"hopper_pwr_{'tfr' if kind == 'TFR' else 'bhf'}_m{RATIO}" / \
        f"rtlsim_sgemm_tcu_wg_tuned_-m{SIZE}-n{SIZE}-k{SIZE}_p0.log"
    return int(re.search(r"PERF: instrs=\d+, cycles=(\d+)", open(log).read()).group(1))


def mem_energy(counts, cac):
    """{item: pJ at 7 nm} for counts {(name, read|write): n}."""
    out = {}
    for (name, kind), n in counts.items():
        out[f"{name} {kind}s"] = n * float(cac[name][f"{kind}_pJ"]) * SCALE_7NM
    return out


def cmu_counts():
    """SRAM, L2 accesses of the CMU for a SIZE^3 GEMM (cmu_design.md 3.4, 4.1)."""
    tm, tn, tk, dim = 128, 64, 64, 16
    tiles = (SIZE // tm) * (SIZE // tn)
    stages = SIZE // tk
    computes = tiles * stages
    blocks = (tk // dim) * (tn // dim)
    rows_a, rows_b = tm * tk * 2 // 32, tk * tn * 2 // 32          # 32-byte operand rows
    acc_rows = tm * (tn // dim)                                      # 64-byte C rows
    first_overwrite = (tn // dim) * tm                               # kb = 0 blocks of a tile's first stage
    return {
        ("cmu_spad_bank", "read"): computes * blocks * (dim + tm),
        ("cmu_spad_bank", "write"): computes * (rows_a + rows_b),
        ("cmu_acc", "write"): computes * blocks * tm,
        ("cmu_acc", "read"): computes * blocks * tm - tiles * first_overwrite + tiles * acc_rows,
        ("l2_bank", "read"): computes * (tm * tk + tk * tn) * 2 // 64,
        ("l2_bank", "write"): SIZE * SIZE * 4 // 64,
    }


def base_counts():
    """Tensor-related accesses of the Hopper-style socket from SimX (per socket)."""
    tcu_lmem = perf(11, r"PERF: tcu: .*?total_lmem_reads=(\d+)")      # 32-byte rows: 8 banks
    gpr_r = perf(11, r"PERF: tcu: .*?total_gpr_reads=\d+ \(tcu=(\d+)\)")
    gpr_w = perf(11, r"PERF: tcu: .*?total_gpr_writes=\d+ \(tcu=(\d+)\)")
    dxa = perf(16, r"PERF: dxa: transfers=\d+, gmem_reads=(\d+)")       # 64-byte lines
    return {
        ("smem32k_bank", "read"): tcu_lmem * 8,
        ("smem32k_bank", "write"): dxa * 16,
        ("gpr_bank", "read"): gpr_r,
        ("gpr_bank", "write"): gpr_w,
        ("l2_bank", "read"): dxa,
        ("l2_bank", "write"): SIZE * SIZE * 4 // 64,
    }


def logic(rows_or_rpt, idle_w, trace_cycles, gemm_cycles):
    """(total pJ, active pJ, leakage W) from per-instance rows or one report.
    Active: (power - idle power) over the replayed trace, so idle stretches in
    the trace (reset, after the kernel) cancel. Total: active plus idle power
    over the GEMM's own cycles."""
    if rows_or_rpt is None or idle_w is None:
        return None
    if isinstance(rows_or_rpt, list):
        p = sum(float(r["total_W"]) for r in rows_or_rpt)
        leak = sum(float(r["leakage_W"]) for r in rows_or_rpt)
    else:
        p, leak = rows_or_rpt[3], rows_or_rpt[2]
    active = (p - idle_w) * trace_cycles / F_HZ * 1e12
    return active + idle_w * gemm_cycles / F_HZ * 1e12, active, leak


def main():
    cac = cacti()
    cmu_cycles = int(re.search(r": (\d+) cycles", open(TRACES / f"cmu_{SIZE}/run.log").read()).group(1))
    base_cycles = perf(7, r"PERF: instrs=\d+, cycles=(\d+)")
    rows = []
    leaks = []   # (design, part, leakage W, GEMM cycles)

    def add(design, part, total_pj, active_pj, note=""):
        rows.append((design, part, total_pj, active_pj, note))

    def sram_leak(design, name, n, cycles):
        leaks.append((design, f"SRAM: {n} x {name}", n * float(cac[name]["leakage_mW"]) / 1e3, cycles))

    # CMU logic
    cells = summary(PE / "pe_c256/summary.csv")
    cell_idle = rpt_total(PE / "pe_idle/power.rpt")
    r = logic(cells, cell_idle and 256 * cell_idle[3], cells and int(cells[0]["cycles"]), cmu_cycles)
    add("CMU", "logic: 256 cells", *(r[:2] if r else (None, None)), "" if r else "pending")
    top = rpt_total(TOP / "top_c256/power.rpt")
    top_idle = rpt_total(TOP / "top_idle/power.rpt")
    top_lines = int(re.search(r"TB PASS: (\d+)", open(TOP / "top_c256/sim.log").read()).group(1))
    r2 = logic(top, top_idle and top_idle[3], top_lines, cmu_cycles)
    add("CMU", "logic: rest of unit", *(r2[:2] if r2 else (None, None)), "" if r2 else "pending")
    for k, v in mem_energy(cmu_counts(), cac).items():
        add("CMU", k, v, v)
    if r and r2:
        leaks.append(("CMU", "logic: cells + rest of unit", r[2] + r2[2], cmu_cycles))
    # SRAMs that differ between the designs; register file and L2 are the same in both
    sram_leak("CMU", "cmu_spad_bank", 4, cmu_cycles)
    sram_leak("CMU", "cmu_acc", 1, cmu_cycles)
    sram_leak("CMU", "smem16k_bank", 32, cmu_cycles)

    # baseline logic, per dot-product type
    for kind, b in TCU.items():
        cores = summary(b / f"tcu_{'tfr' if kind == 'TFR' else 'bhf'}{SIZE}/summary.csv")
        idle = rpt_total(b / "tcu_idle/power.rpt")
        if cores:
            lines = int(cores[0]["cycles"])
            gemm = rtlsim_cycles(kind)
            r3 = logic(cores, idle and len(cores) * idle[3], lines, gemm)
            add(f"Hopper-style ({kind})", "logic: 4 tensor units", *(r3[:2] if r3 else (None, None)),
                f"rtlsim: GEMM {gemm} cycles, trace {lines}" + ("" if r3 else ", idle pending"))
            leaks.append((f"Hopper-style ({kind})", "logic: 4 tensor units",
                          sum(float(c["leakage_W"]) for c in cores), gemm))
            sram_leak(f"Hopper-style ({kind})", "smem32k_bank", 32, gemm)
        else:
            add(f"Hopper-style ({kind})", "logic: 4 tensor units", None, None, "pending")
        for k, v in mem_energy(base_counts(), cac).items():
            add(f"Hopper-style ({kind})", k, v, v)

    print(f"GEMM {SIZE}^3 fp16 -> fp32; CMU {cmu_cycles} cycles, Hopper-style {base_cycles} cycles (SimX) at {MHZ} MHz")
    print(f"{'design':24s} {'part':28s} {'total nJ':>10s} {'active nJ':>10s}")
    for d, p, t, a, n in rows:
        f = lambda x: f"{x / 1000:10.1f}" if x is not None else f"{'-':>10s}"
        print(f"{d:24s} {p:28s} {f(t)} {f(a)}  {n}")
    for d in dict.fromkeys(r[0] for r in rows):
        part = [r for r in rows if r[0] == d]
        if all(r[3] is not None for r in part):
            print(f"{d:24s} {'SUM':28s} {sum(r[2] for r in part) / 1000:10.1f} {sum(r[3] for r in part) / 1000:10.1f}")
    print("\nLeakage (not in the totals above): logic from OpenSTA (7 nm), SRAM from CACTI "
          "(22 nm itrs-hp, not scaled); energy over the GEMM's cycles")
    print(f"{'design':24s} {'part':28s} {'mW':>10s} {'nJ':>10s}")
    for d, p, w, cyc in leaks:
        print(f"{d:24s} {p:28s} {w * 1e3:10.3f} {w * cyc / F_HZ * 1e9:10.1f}")
    for d in dict.fromkeys(l[0] for l in leaks):
        part = [l for l in leaks if l[0] == d]
        print(f"{d:24s} {'SUM':28s} {sum(l[2] for l in part) * 1e3:10.3f} "
              f"{sum(l[2] * l[3] for l in part) / F_HZ * 1e9:10.1f}")
    if len(sys.argv) > 1:
        with open(sys.argv[1], "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["design", "part", "total_pJ", "active_pJ", "note"])
            w.writerows(rows)


if __name__ == "__main__":
    main()

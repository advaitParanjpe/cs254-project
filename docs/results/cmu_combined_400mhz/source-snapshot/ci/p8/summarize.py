#!/usr/bin/env python3
"""Summarize the ci/p8/baselines.sh logs as the progress report's tables.

Reads <repo>/build_p8_<design>/p8-logs/simx_<app>_<size>_p<class>.log and prints
MAC utilization per design and size (class-1 logs, or any class with cycles)
and register-file / instruction traffic per thousand MACs (class-11 logs).
"""
import re
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
# design -> (label, peak fp16 MACs per cycle)
DESIGNS = {
    "volta":        ("Volta-style, 8 cores, stock kernel, queue 8", 8 * 32),
    "volta-stock":  ("Volta-style, 8 cores, stock kernel, v3.0 defaults", 8 * 32),
    "hopper-stock": ("Hopper-style, 4 cores, stock kernel, v3.0 defaults", 4 * 64),
    "hopper":       ("Hopper-style, 4 cores, tuned kernel, frozen baseline", 4 * 64),
}
NAME = re.compile(r"simx_(?P<app>\w+?)_(?P<size>\d+)_p(?P<perf>\d+)\.log$")
TCU = re.compile(r"^PERF: tcu: .*total_gpr_reads=(\d+) \(tcu=(\d+)\), total_gpr_writes=(\d+) "
                 r"\(tcu=(\d+)\), total_kernel_instrs=(\d+)", re.M)


def collect():
    rows = {}
    for design in DESIGNS:
        logs = REPO / f"build_p8_{design}" / "p8-logs"
        for log in sorted(logs.glob("simx_*.log")):
            m = NAME.match(log.name)
            if not m:
                continue
            text = log.read_text(errors="replace")
            size = int(m.group("size"))
            row = rows.setdefault((design, size), {"passed": True})
            row["passed"] &= "PASSED!" in text
            c = re.search(r"^PERF: instrs=\d+, cycles=(\d+)", text, re.M)
            if c and "cycles" not in row:
                row["cycles"] = int(c.group(1))
            t = TCU.search(text)
            if t:
                row["gpr"] = tuple(int(x) for x in t.groups())
    return rows


def main():
    rows = collect()
    if not rows:
        raise SystemExit(f"no logs under {REPO}/build_p8_*/p8-logs; run ci/p8/baselines.sh first")
    sizes = sorted({s for _, s in rows})
    print("MAC utilization, cycles in parentheses (pass = matches the CPU reference)\n")
    print("| design | " + " | ".join(f"{s}^3" for s in sizes) + " |")
    print("|---|" + "---|" * len(sizes))
    for design, (label, peak) in DESIGNS.items():
        cells = []
        for s in sizes:
            r = rows.get((design, s))
            if not r or "cycles" not in r:
                cells.append("—")
                continue
            util = s ** 3 / (r["cycles"] * peak)
            cells.append(f"{util:.1%} ({r['cycles']:,}){'' if r['passed'] else ' FAILED'}")
        if any(c != "—" for c in cells):
            print(f"| {label} | " + " | ".join(cells) + " |")

    print("\nPer thousand MACs (tensor-unit share in parentheses), largest size run\n")
    print("| design | size | register reads | register writes | kernel instructions |")
    print("|---|---|---|---|---|")
    for design, (label, _) in DESIGNS.items():
        have = [s for s in sizes if "gpr" in rows.get((design, s), {})]
        if not have:
            continue
        s = max(have)
        rd, rd_t, wr, wr_t, ki = rows[(design, s)]["gpr"]
        kmac = s ** 3 / 1000
        print(f"| {label} | {s}^3 | {rd / kmac:.0f} ({rd_t / kmac:.0f}) | {wr / kmac:.0f} ({wr_t / kmac:.0f}) "
              f"| {ki / kmac:.1f} |")


if __name__ == "__main__":
    main()

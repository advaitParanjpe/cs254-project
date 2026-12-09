#!/usr/bin/env python3
"""Per-access SRAM energy from CACTI 7 (cmu_design.md 8.7).

Every on-chip memory both designs access, modelled the same way: CACTI 7 at
22 nm (its smallest node), itrs-hp cells and periphery, 360 K, one bank per
physical RAM, scratch-RAM ("ram") type except the L2. Writes cacti/<name>.cfg
and .out and cacti/cacti.csv with read and write energy per access (pJ),
leakage per RAM (mW), access time (ns) and area (mm^2).
Usage: cacti_run.py [cacti binary]
"""
import csv
import re
import os
import subprocess
import sys
from pathlib import Path

CACTI = Path(sys.argv[1] if len(sys.argv) > 1 else
             Path(os.environ.get("TOOLDIR", Path.home() / "tools")) / "cacti-dl/cacti-master/cacti")
OUT = Path(__file__).resolve().parent / "cacti"

# name: (bytes, block bytes, associativity, read-write ports, read ports, write ports, type, what)
MEMS = {
    "smem32k_bank": (4096, 4, 1, 1, 0, 0, "ram", "shared memory bank, 32 KB per core (Hopper-style): 1024 x 32 b"),
    "smem16k_bank": (2048, 4, 1, 1, 0, 0, "ram", "shared memory bank, 16 KB per core (CMU design): 512 x 32 b"),
    "gpr_bank":     (2048, 32, 1, 0, 1, 1, "ram", "register file bank: 64 x 256 b, 1R1W (8 per core)"),
    "cmu_spad_bank": (16384, 32, 1, 0, 1, 1, "ram", "CMU operand SRAM bank: 512 x 256 b, 1R1W (4)"),
    "cmu_acc":      (32768, 64, 1, 0, 1, 1, "ram", "CMU accumulator SRAM: 512 x 512 b, 1R1W"),
    "l2_bank":      (131072, 64, 8, 1, 0, 0, "cache", "L2 bank: 128 KB, 8-way, 64 B lines (512 KB in 4 banks)"),
}

OVERRIDES = {
    "-size (bytes)": "{size}",
    "-block size (bytes)": "{block}",
    "-associativity": "{assoc}",
    "-read-write port": "{rw}",
    "-exclusive read port": "{rd}",
    "-exclusive write port": "{wr}",
    "-UCA bank count": "1",
    "-technology (u)": "0.022",
    "-output/input bus width": "{bus}",
    "-cache type": '"{kind}"',
}


def config(template, size, block, assoc, rw, rd, wr, kind):
    vals = dict(size=size, block=block, assoc=assoc, rw=rw, rd=rd, wr=wr, bus=block * 8, kind=kind)
    out, seen = [], set()
    for line in template.splitlines():
        key = next((k for k in OVERRIDES if line.startswith(k + " ")), None)
        if key and key not in seen:
            out.append(f"{key} {OVERRIDES[key].format(**vals)}")
            seen.add(key)
        elif key:
            continue
        else:
            out.append(line)
    missing = set(OVERRIDES) - seen
    assert not missing, missing
    return "\n".join(out) + "\n"


def num(text, pattern):
    m = re.search(pattern, text)
    return float(m.group(1)) if m else float("nan")


def main():
    OUT.mkdir(exist_ok=True)
    template = (CACTI.parent / "cache.cfg").read_text()
    rows = []
    for name, (size, block, assoc, rw, rd, wr, kind, what) in MEMS.items():
        cfg = OUT / f"{name}.cfg"
        cfg.write_text(config(template, size, block, assoc, rw, rd, wr, kind))
        res = subprocess.run([str(CACTI), "-infile", str(cfg)], cwd=CACTI.parent,
                             capture_output=True, text=True, timeout=600)
        (OUT / f"{name}.out").write_text(res.stdout + res.stderr)
        t = res.stdout
        row = {
            "name": name, "what": what, "bytes": size, "block_bytes": block,
            "read_pJ": 1000 * num(t, r"Total dynamic read energy per access \(nJ\): ([\d.eE+-]+)"),
            "write_pJ": 1000 * num(t, r"Total dynamic write energy per access \(nJ\): ([\d.eE+-]+)"),
            "leakage_mW": num(t, r"Total leakage power of a bank \(mW\): ([\d.eE+-]+)"),
            "access_ns": num(t, r"Access time \(ns\): ([\d.eE+-]+)"),
            "area_mm2": num(t, r"Cache height x width \(mm\): ([\d.eE+-]+)") *
                        num(t, r"Cache height x width \(mm\): [\d.eE+-]+ x ([\d.eE+-]+)"),
        }
        rows.append(row)
        print(f"{name:14s} read {row['read_pJ']:8.3f} pJ  write {row['write_pJ']:8.3f} pJ  "
              f"leak {row['leakage_mW']:7.3f} mW  access {row['access_ns']:.3f} ns")
    with open(OUT / "cacti.csv", "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0]))
        w.writeheader()
        w.writerows(rows)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Rename a mapped netlist's escaped identifiers to short plain ones (cmu_design.md 8.7).

Verilator 5.050 with --trace-saif stops with an internal error ("String not in
reverse hash map") on the TFR tensor unit's netlist, whose assigns concatenate
long escaped names (\\tcu_unit...pipe_merged.data_in [317:308], ...). Each
escaped identifier becomes esc_<n>; ports, cells and connectivity are
unchanged, so power is the same. The renamed netlist is used for both the
gate-level simulation and OpenSTA, so SAIF names still match.
Usage: shorten_ids.py <netlist> <out> [map out]
"""
import re
import sys

src, dst = sys.argv[1:3]
text = open(src).read()
ids = {}
def sub(m):
    name = m.group(0)
    if name not in ids:
        ids[name] = f"esc_{len(ids)}"
    return ids[name]
out = re.sub(r"\\\S+", sub, text)
assert not re.search(r"\besc_\d+\b", text), "esc_ names already in the netlist"
open(dst, "w").write(out)
if len(sys.argv) > 3:
    with open(sys.argv[3], "w") as f:
        for k, v in ids.items():
            f.write(f"{v} {k}\n")
print(f"{dst}: {len(ids)} escaped identifiers renamed")

#!/usr/bin/env python3
"""Simulation copy of the ASAP7 RVT cell library for gate-level replay (cmu_design.md 8.7).

Verilator compiles the library's flops, built on sequential UDPs (altos_dff),
into blocking level-sensitive code: while CLK is 1, the stored value follows D.
Whether a flop-to-flop chain then holds one value per stage depends on
evaluation order; in the full CMU netlist the 32-deep metadata pipe of the
array collapses and a block finishes 34 cycles early. Here each flop cell the
netlists use is replaced by an edge-triggered model with the same pins and
function (QN = ~D at the rising edge, starting at 0 like the UDP model).
Usage: sim_cells.py <asap7_rvt_cells.v> <output>
"""
import re
import sys

REPLACE = {
    "DFFHQNx1_ASAP7_75t_R": "    output reg QN;\n    input D, CLK;\n    always @(posedge CLK) QN <= ~D;\n",
}

src, dst = sys.argv[1:3]
text = open(src).read()
for name, body in REPLACE.items():
    pat = re.compile(r"^module %s \(([^)]*)\);.*?^endmodule\n" % re.escape(name), re.S | re.M)
    m = pat.search(text)
    assert m, name
    text = text[:m.start()] + f"module {name} ({m.group(1)});\n{body}endmodule\n" + text[m.end():]
open(dst, "w").write(text)
print(f"{dst}: replaced {', '.join(REPLACE)}")

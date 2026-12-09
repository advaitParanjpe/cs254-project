#!/usr/bin/env python3
"""Idle port trace for the idle-power runs (cmu_design.md 8.7).

Copies a real trace's header and its lines up to the first one with a valid
input asserted (reset, then the unit sitting idle), then repeats the last idle
line until the trace is `cycles` lines long. If the unit leaves reset straight
into work, the idle line is that first working line with its valid inputs
cleared (its outputs are then not the idle ones: idle runs are not checked). Replayed through the same gate-level
binary, it gives the power of the unit clocked with nothing to do; active
energy is the run's energy minus that power times the run's time.
Usage: idle_trace.py <trace> <out> <cycles> [valid input ...]
(valid inputs default to every input whose name ends in "valid")
"""
import sys

src, dst, cycles = sys.argv[1], sys.argv[2], int(sys.argv[3])
with open(src) as f:
    hdr = f.readline()
    names = hdr.split()
    ins = names[2:names.index(";")]
    valids = sys.argv[4:] or [n for n in ins if n.endswith("valid")]
    idx = [ins.index(v) for v in valids]
    rst = ins.index("reset")
    lines = []
    for line in f:
        v = line.split()
        if int(v[rst], 16) == 0 and any(int(v[i], 16) for i in idx):   # valids mean nothing in reset
            if int(v[rst], 16) == 0 and (not lines or int(lines[-1].split()[rst], 16)):
                for i in idx:
                    v[i] = "0"
                lines.append(" " + " ".join(v) + "\n")
            break
        lines.append(line)
assert lines and int(lines[-1].split()[rst], 16) == 0, "no idle line after reset"
lines += [lines[-1]] * (cycles - len(lines))
with open(dst, "w") as f:
    f.write(hdr)
    f.writelines(lines)
print(f"{dst}: {len(lines)} lines")

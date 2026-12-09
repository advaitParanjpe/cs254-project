#!/usr/bin/env python3
"""Area per module including submodules, from a hierarchical yosys
`stat -liberty` report (stat_lib.rpt of a YOSYS_FLATTEN=0 run).
Usage: area_tree.py stat_lib.rpt [depth]"""
import re, sys
from functools import lru_cache

text = open(sys.argv[1]).read()
depth = int(sys.argv[2]) if len(sys.argv) > 2 else 3
own, subs, seq = {}, {}, {}
for sec in re.split(r"\n=== ", text)[1:]:
    name = sec.split(" ===", 1)[0].strip()
    if name == "design hierarchy":
        continue
    m = re.search(r"Chip area for module '([^']*)': ([\d.]+)", sec)
    own[name] = float(m.group(2)) if m else 0.0
    s = re.search(r"used for sequential elements: ([\d.]+)", sec)
    seq[name] = float(s.group(1)) if s else 0.0
    kids = {}
    part = re.split(r"\n\s+\d+\s+-\s+submodules\n", sec, maxsplit=1)
    if len(part) > 1:
        for line in part[1].splitlines():
            mm = re.match(r"\s+(\d+)\s+-\s+(\S+)$", line)
            if not mm:
                break
            kids[mm.group(2)] = kids.get(mm.group(2), 0) + int(mm.group(1))
    subs[name] = kids

def find(n):
    if n in own:
        return n
    for k in own:
        if k.endswith("\\" + n) or k == n:
            return k
    return None

@lru_cache(None)
def total(n):
    k = find(n)
    if k is None:
        return 0.0, 0.0
    a, s = own[k], seq[k]
    for c, cnt in subs[k].items():
        ca, cs = total(c)
        a += cnt * ca
        s += cnt * cs
    return a, s

def short(n):
    return re.sub(r"^\$paramod\$[0-9a-f]+\\|^\$paramod\\|\\", "", n).split("\\")[-1]

def show(n, level, cnt=1):
    a, s = total(n)
    print(f"{'  ' * level}{short(find(n) or n):<34} x{cnt:<4} {cnt * a:12.1f} um^2  (seq {cnt * s:10.1f})")
    if level + 1 < depth:
        k = find(n)
        for c, cc in sorted(subs.get(k, {}).items(), key=lambda kv: -kv[1] * total(kv[0])[0]):
            if total(c)[0] * cc > 0:
                show(c, level + 1, cc)

top = [n for n in own if n.endswith("_top") or "top" in n.lower()]
show(top[0] if top else list(own)[-1], 0)

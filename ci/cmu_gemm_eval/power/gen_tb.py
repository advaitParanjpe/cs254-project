#!/usr/bin/env python3
"""Generate a gate-level replay testbench for power.sh (cmu_design.md 8.7).

The RTL run writes a port trace: a header line
    # in <input> ... ; out <output>[@<valid>] ...
then one line per clock edge with those fields in hex, taken after the inputs
for that edge are set. The testbench drives the mapped netlist's inputs from
each line half a cycle before the rising edge, compares the listed outputs a
quarter cycle later (an output written name@valid only when valid is 1), and
dumps SAIF. Inputs not in the trace are held at 0.

The netlist's SRAMs are Yosys blackboxes named $paramod$<hash>\\VX_*_ram_asic;
each gets a wrapper that instantiates the behavioural stub in
hw/syn/libs/no_mem with the parameters recorded in the Yosys JSON.

Usage: gen_tb.py <build dir> <top> <trace> <out dir> [skip] [arm input]
Checks start after `skip` lines and, given an arm input, 4 lines after that
input is first 1 (registers the run has not yet written, such as a cell's
second weight register, start random in the RTL run and all ones here).
Writes <out dir>/tb.sv, srams.v and tb.f (run the binary with +trace=<trace>).
"""
import json
import os
import re
import sys
from pathlib import Path

VH = Path(os.environ.get("P8_TREE", Path(__file__).resolve().parents[3]))
HALF = round(1e6 / (2 * float(os.environ.get("P8_MHZ", "400"))))  # half clock period, ps


def ports(netlist, top):
    """(direction, name, width) of the top module's ports, in order."""
    out, inside = [], False
    decl = re.compile(r"^\s*(input|output)\s+(?:\[(\d+):(\d+)\]\s+)?(\\?\S+?)\s*;")
    with open(netlist) as f:
        for line in f:
            if line.startswith(f"module {top}("):
                inside = True
            elif inside and line.startswith("endmodule"):
                break
            elif inside:
                m = decl.match(line)
                if m:
                    w = int(m.group(2)) - int(m.group(3)) + 1 if m.group(2) else 1
                    out.append((m.group(1), m.group(4), w))
    if not out:
        sys.exit(f"no ports for {top} in {netlist}")
    return out


def sram_wrappers(jfile):
    j = json.load(open(jfile))
    text, n = [], 0
    for name, m in j["modules"].items():
        base = m.get("attributes", {}).get("hdlname")
        if not name.startswith("$paramod") or base not in ("VX_dp_ram_asic", "VX_sp_ram_asic"):
            continue
        params = {k: int(v, 2) for k, v in m["parameter_default_values"].items() if k != "ADDRW"}
        pl = list(m["ports"].items())
        text.append(f"module \\{name} ({', '.join(p for p, _ in pl)});")
        for p, d in pl:
            w = len(d["bits"])
            text.append(f"  {d['direction']} {'[%d:0] ' % (w - 1) if w > 1 else ''}{p};")
        ps = ", ".join(f".{k}({v})" for k, v in params.items())
        text.append(f"  {base} #({ps}) m ({', '.join(f'.{p}({p})' for p, _ in pl)});")
        text.append("endmodule\n")
        n += 1
    return "\n".join(text), n


def main():
    build, top, trace, outdir = sys.argv[1:5]
    skip = int(sys.argv[5]) if len(sys.argv) > 5 else 0
    arm = sys.argv[6] if len(sys.argv) > 6 else None
    build, outdir = Path(build), Path(outdir)
    outdir.mkdir(parents=True, exist_ok=True)
    pl = ports(build / "out" / f"{top}_mapped.v", top)
    width = {n: w for _, n, w in pl}
    with open(trace) as f:
        hdr = f.readline().split()
    assert hdr[0] == "#" and hdr[1] == "in" and ";" in hdr, "bad trace header"
    semi = hdr.index(";")
    ins = hdr[2:semi]
    assert hdr[semi + 1] == "out"
    outs = [(o.split("@") + [None])[:2] for o in hdr[semi + 2:]]
    for n in ins + [o for o, _ in outs]:
        assert n in width, f"trace field {n} is not a port of {top}"

    L = ["`timescale 1ps/1ps", "module tb;", f"    localparam HALF = {HALF};",
         "    reg clk = 0;"]
    for d, n, w in pl:
        if n == "clk":
            continue
        rng = f"[{w - 1}:0] " if w > 1 else ""
        L.append(f"    {'reg ' if d == 'input' else 'wire'} {rng}{n}{' = 0' if d == 'input' else ''};")
    for o, _ in outs:
        w = width[o]
        L.append(f"    reg {'[%d:0] ' % (w - 1) if w > 1 else ''}x_{o};")
    conns = ", ".join(f".{n}({n})" for _, n, _ in pl)
    L += [f"    {top} dut ({conns});", "",
          "    always #HALF clk = ~clk;", "",
          "    integer fd, r, lines = 0, errs = 0, armed = -1;",
          "    string trace, hdr;",
          "    task automatic mismatch(input string name, input integer ln);",
          "        errs++;",
          "        if (errs <= 20) $display(\"TB mismatch: %s at trace line %0d\", name, ln);",
          "    endtask", "",
          "    initial begin",
          "        if (!$value$plusargs(\"trace=%s\", trace)) $fatal(1, \"+trace=<file> missing\");",
          "        fd = $fopen(trace, \"r\");",
          "        if (fd == 0) $fatal(1, \"cannot open trace\");",
          "        r = $fgets(hdr, fd);",
          "        $dumpfile(\"gate_raw.saif\");",
          "        $dumpvars(0, tb);",
          "        forever begin"]
    fields = ins + [f"x_{o}" for o, _ in outs]
    L.append(f"            r = $fscanf(fd, \"{' '.join(['%h'] * len(fields))}\\n\", {', '.join(fields)});")
    L += [f"            if (r != {len(fields)}) break;",
          "            lines++;"]
    if arm:
        L.append(f"            if (armed < 0 && {arm}) armed = lines;")
    L += [
          "            #(HALF / 2);"]
    for o, v in outs:
        cond = f"lines > {skip} && " + ("armed >= 0 && lines > armed + 4 && " if arm else "") + (f"{v} && " if v else "")
        L.append(f"            if ({cond}{o} != x_{o}) begin mismatch(\"{o}\", lines); "
                 f"if (errs <= 5) $display(\"  got %h expected %h\", {o}, x_{o}); end")
    L += ["            @(negedge clk);",
          "        end",
          "        $display(\"TB lines=%0d mismatches=%0d\", lines, errs);",
          "        if (errs == 0 && lines > 0) $display(\"TB PASS: %0d cycles replayed\", lines);",
          "        else $display(\"TB FAIL\");",
          "        $finish;",
          "    end",
          "endmodule", ""]
    (outdir / "tb.sv").write_text("\n".join(L))

    srams, n = sram_wrappers(build / "out" / f"{top}.json")
    (outdir / "srams.v").write_text(srams)
    stubs = VH / "hw/syn/libs/no_mem"
    (outdir / "tb.f").write_text("\n".join([str(stubs / "VX_dp_ram_asic.v"), str(stubs / "VX_sp_ram_asic.v"),
                                            str(outdir / "srams.v"), str(outdir / "tb.sv")]) + "\n")
    print(f"{top}: {len(ins)} traced inputs, {len(outs)} checked outputs, {n} SRAM wrappers -> {outdir}")


if __name__ == "__main__":
    main()

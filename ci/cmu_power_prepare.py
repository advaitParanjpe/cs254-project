#!/usr/bin/env python3
"""Preserve exact RTL-register activity correspondence in a mapped power netlist.

Yosys/ABC do not retime this flow. Register cell identities therefore survive
mapping, including conversion of a positive RTL Q into a library QN output.
Only names and wire aliases change here; cells and connections stay identical.
"""
import argparse
import json
from pathlib import Path
import subprocess
import hashlib
import re


def simulation_ram_alias(name):
    # VX_dp_ram's non-SYNTHESIS branch declares the same RAM at module scope.
    # Restrict this correspondence to its unmasked write-first implementation.
    match = re.fullmatch(r'(.*\.dp_ram)\.g_no_asic\.(g_async|g_sync\.genblk1)\.(?:g_auto|g_lutram)\.g_write_first\.g_no_wren\.(ram\[\d+\]\[\d+\]|raddr_r\[\d+\])', name)
    if not match:
        return None
    root, mode, state = match.groups()
    if state.startswith('ram['):
        return root + '.' + state
    if mode == 'g_sync.genblk1':
        return root + '.g_sync.g_write_first.' + state
    return None


def simulation_buffer_alias(name):
    # sv2v retains two anonymous else-if scopes that Verilator omits in VX_elastic_buffer.
    match = re.fullmatch(r'(.*)\.genblk1\.genblk1\.g_eb2\.stream_buffer\.g_buffer\.(buffer_r\[\d+\])', name)
    return match[1] + '.g_eb2.stream_buffer.g_buffer.' + match[2] if match else None


def graph_signature(design):
    """Cell names/attributes and wire aliases are not electrical connectivity."""
    graph = {}
    for name, module in design['modules'].items():
        cells = [json.dumps({k: cell.get(k, {}) for k in ('type', 'parameters', 'connections')}, sort_keys=True)
                 for cell in module['cells'].values()]
        graph[name] = dict(ports=module['ports'], cells=sorted(cells))
    return hashlib.sha256(json.dumps(graph, sort_keys=True).encode()).hexdigest()


def prepare(before, after):
    original_graph = graph_signature(after)
    aliases, counts = {}, {}
    for name, module in after['modules'].items():
        if name not in before['modules'] or module.get('attributes', {}).get('blackbox'):
            continue
        original = before['modules'][name]
        bit_names = {}
        for wire, net in original['netnames'].items():
            if net.get('hide_name') or wire.startswith('$'):
                continue
            for index, bit in enumerate(net['bits']):
                suffix = f'[{index + net.get("offset", 0)}]' if len(net['bits']) > 1 else ''
                bit_names.setdefault(bit, []).append(wire + suffix)
        aliases[name] = {}
        counts[name] = dict(registers=0, mapped=0, named=0)
        for cell_name, cell in original['cells'].items():
            if not cell['type'].startswith(('$_DFF', '$_SDFF')):
                continue
            if len(cell['connections'].get('Q', [])) != 1:
                raise ValueError('expected scalar register after techmap')
            counts[name]['registers'] += 1
            mapped = module['cells'].get(cell_name)
            if mapped is None:
                continue  # Constant/dead registers may disappear; report the count.
            if mapped['type'] not in ('DFFHQNx1_ASAP7_75t_R', 'DFFHQx4_ASAP7_75t_R'):
                raise ValueError('unsupported sequential cell; verify edge and Q/QN semantics')
            port = 'QN' if 'QN' in mapped['connections'] else 'Q'
            bits = mapped['connections'].get(port, [])
            if len(bits) != 1:
                raise ValueError('unsupported mapped register output')
            counts[name]['mapped'] += 1
            candidates = bit_names.get(cell['connections']['Q'][0], [])
            if not candidates:
                continue
            counts[name]['named'] += 1
            wire = f'__power_q_{counts[name]["named"]:06}'
            if wire in module['netnames']:
                raise ValueError('reserved power alias exists')
            module['netnames'][wire] = dict(hide_name=0, bits=bits, attributes={})
            for candidate in candidates:
                aliases[name].setdefault(candidate, []).append(dict(wire=wire, inverted=port == 'QN'))
                simulation_name = simulation_ram_alias(candidate) or simulation_buffer_alias(candidate)
                if simulation_name:
                    aliases[name].setdefault(simulation_name, []).append(dict(wire=wire, inverted=port == 'QN'))
        # Write legal, stable identifiers rather than Verilog's anonymous renaming.
        for kind, prefix in [('cells', '__power_cell_'), ('netnames', '__power_net_')]:
            renamed = {}
            for index, (key, value) in enumerate(module[kind].items()):
                if key.startswith('$') or value.get('hide_name'):
                    key = f'{prefix}{index:06}'
                    value['hide_name'] = 0
                if key in renamed:
                    raise ValueError('power identifier collision')
                renamed[key] = value
            module[kind] = renamed
    if graph_signature(after) != original_graph:
        raise ValueError('power preparation changed cells, ports, or connections')
    return aliases, counts


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--pre-json', type=Path, required=True)
    ap.add_argument('--mapped-json', type=Path, required=True)
    ap.add_argument('--yosys', type=Path, required=True)
    ap.add_argument('--output', type=Path, required=True)
    args = ap.parse_args()
    output = args.output.resolve(); output.mkdir(parents=True, exist_ok=False)
    mapped = json.loads(args.mapped_json.read_text())
    aliases, counts = prepare(json.loads(args.pre_json.read_text()), mapped)
    (output/'registers.json').write_text(json.dumps(dict(aliases=aliases, counts=counts, graph_sha256=graph_signature(mapped)), indent=2)+'\n')
    (output/'input.json').write_text(json.dumps(mapped))
    script = f'read_json {output}/input.json\nwrite_verilog -noattr -noexpr -norename {output}/power.v\nwrite_json {output}/power.json\n'
    (output/'prepare.ys').write_text(script)
    with (output/'prepare.log').open('w') as log:
        subprocess.run([str(args.yosys.resolve()), '-Q', '-T', '-s', str(output/'prepare.ys')], stdout=log, stderr=subprocess.STDOUT, check=True)
    print(json.dumps(counts))


if __name__ == '__main__':
    main()

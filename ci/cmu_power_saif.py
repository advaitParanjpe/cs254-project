#!/usr/bin/env python3
"""Match RTL SAIF nets to a flattened Yosys netlist without inventing activity."""
import argparse
import gzip
import json
from pathlib import Path
import re
from collections import defaultdict, deque


def extend_buffer_activity(groups, modules, top, children):
    """Transfer measured activity across mapped wire aliases, buffers and inverters.

    This also annotates inverted flop outputs when the retained RTL register name
    is on the other side of a mapping inverter. No logic-cone estimate is made.
    """
    added = 0
    for instance, group in groups.items():
        module = modules[children[top][instance] if instance else top]
        wires, names, edges = {}, {}, defaultdict(list)
        for name, net in module['netnames'].items():
            bits = net['bits']
            for i, bit in enumerate(bits):
                if not isinstance(bit, int):
                    continue
                index = i + net.get('offset', 0)
                wire = f'{name}[{index}]' if len(bits) > 1 else name
                wires[wire] = bit
                names.setdefault(bit, wire)
        for cell in module['cells'].values():
            kind, ports = cell['type'], cell['connections']
            if not kind.startswith(('INV', 'BUF')) or set(ports) != {'A', 'Y'}:
                continue
            if len(ports['A']) != 1 or len(ports['Y']) != 1:
                continue
            a, y = ports['A'][0], ports['Y'][0]
            if isinstance(a, int) and isinstance(y, int):
                inverse = kind.startswith('INV')
                edges[a].append((y, inverse)); edges[y].append((a, inverse))
        values = {}
        for wire, activity in group.items():
            bit = wires.get(wire)
            if bit is None:
                continue
            if bit in values and values[bit] != activity:
                raise ValueError(f'inconsistent measured aliases: {instance}/{wire}')
            values[bit] = activity
        queue = deque(values)
        while queue:
            bit = queue.popleft()
            for other, inverse in edges[bit]:
                value = values[bit]
                if inverse:
                    value = (value[1], value[0], *value[2:])
                if other in values:
                    if values[other] != value:
                        raise ValueError('measured buffer/inverter activity is inconsistent')
                    continue
                values[other] = value; queue.append(other)
                if other in names and names[other] not in group:
                    group[names[other]] = value; added += 1
    return added


def mapped_nets(path):
    modules, instances = {}, {}
    module = None
    for line in path.read_text().splitlines():
        match = re.match(r'module (\S+)\(', line)
        if match:
            module = match[1]
            modules[module] = set()
            instances[module] = {}
        net = re.match(r'\s*(?:wire|input|output)\s+(?:\[(\d+):(\d+)\]\s+)?(\\\S+|\w+)\s*;', line)
        if net:
            high, low, name = net.groups()
            name = name.lstrip('\\')
            if high is None:
                modules[module].add(name)
            else:
                modules[module].update(f'{name}[{i}]' for i in range(int(low), int(high)+1))
        cell = re.match(r'\s+(\S+)\s+(\\\S+|\w+)\s+\(', line)
        if cell and module:
            instances[module][cell[2].lstrip('\\')] = cell[1]
    return modules, instances


def activities(path, scope_suffix=None):
    opener = gzip.open if str(path).endswith('.gz') else open
    stack = []
    duration = None
    active = scope_suffix is None
    def selected():
        names = tuple(s[1] for s in stack)
        return scope_suffix is None or any(names[i:i+len(scope_suffix)] == scope_suffix for i in range(len(names)-len(scope_suffix)+1))
    with opener(path, 'rt') as stream:
        for line in stream:
            indent = len(line) - len(line.lstrip())
            match = re.match(r'\s*\(INSTANCE (\S+)\s*$', line)
            if match:
                stack.append((indent, match[1].replace('\\', '')))
                active = selected()
                continue
            if line.strip() == ')' and stack and indent == stack[-1][0]:
                stack.pop()
                active = selected()
            if duration is None:
                match = re.search(r'\(DURATION (\d+)\)', line)
                if match:
                    duration = int(match[1])
            if not active:
                continue
            match = re.match(r'\s*\((.+?) \(T0 (\d+)\) \(T1 (\d+)\) \(TZ (\d+)\) \(TX (\d+)\) \(TB (\d+)\) \(TC (\d+)\)\)', line)
            if match:
                values = tuple(map(int, match.groups()[1:]))
                if duration is None or sum(values[:5]) != duration:
                    raise ValueError('invalid SAIF occupancy or missing duration')
                yield tuple(s[1] for s in stack), match[1].replace('\\[', '[').replace('\\]', ']'), values, duration


def extract(source, netlist, scope_suffix, top, prefix, mhz, output, mapped_json=None, register_map=None):
    if mhz <= 0:
        raise ValueError('clock must be positive')
    nets, children = mapped_nets(netlist)
    aliases = json.loads(register_map.read_text())['aliases'] if register_map else {}
    if top not in nets:
        raise ValueError('top module missing from mapped netlist')
    suffix = tuple(scope_suffix.split('/'))
    roots = set()
    groups = {'': {}}
    source_bits = 0
    register_bits = set()
    register_sources = {}
    last_scope = None
    for scope, name, values, duration in activities(source, suffix):
        if scope != last_scope:
            index = next(i for i in range(len(scope)-len(suffix)+1) if scope[i:i+len(suffix)] == suffix) + len(suffix)
            roots.add(scope[:index])
            if len(roots) > 1:
                raise ValueError('scope suffix matches multiple instances')
            relative = tuple(prefix.split('.')) if prefix else ()
            relative += scope[index:]
            prefixes = [('', '.'.join(relative))]
            if scope[index:] == ():
                prefixes.append(('', ''))
            for j in range(len(relative), 0, -1):
                instance = '.'.join(relative[:j])
                child = children[top].get(instance)
                if child in nets:
                    prefixes.append((instance, '.'.join(relative[j:])))
                    break
            last_scope = scope
        source_bits += 1
        candidates = [(instance, f'{start}.{name}' if start else name) for instance,start in prefixes]
        for instance, wire in candidates:
            module = children[top][instance] if instance else top
            for alias in aliases.get(module, {}).get(wire, []):
                target = alias['wire']
                if target not in nets[module]:
                    raise ValueError('register alias missing from power netlist')
                activity = (values[1], values[0], *values[2:]) if alias['inverted'] else values
                previous = groups.setdefault(instance, {}).get(target)
                if previous is not None and previous != activity:
                    raise ValueError(f'inconsistent register aliases: {instance}/{target}: {register_sources[(instance,target)]}={previous}, {wire}={activity}')
                groups[instance][target] = activity
                register_sources[(instance,target)] = wire
                register_bits.add((instance, target))
            if wire in nets[module]:
                previous = groups.setdefault(instance, {}).get(wire)
                if previous is not None and previous != values:
                    raise ValueError(f'conflicting activity for {instance}/{wire}')
                groups[instance][wire] = values
    if not roots or not groups['']:
        raise ValueError('scope not found or no root nets matched')
    measured_bits = sum(map(len, groups.values()))
    missing_registers = {}
    for instance in groups:
        module = children[top][instance] if instance else top
        missing = defaultdict(list)
        for name, targets in aliases.get(module, {}).items():
            for target in targets:
                if (instance, target['wire']) not in register_bits:
                    missing[target['wire']].append(name)
        if missing:
            missing_registers[instance or top] = dict(missing)
    inferred_bits = 0
    if mapped_json:
        inferred_bits = extend_buffer_activity(groups, json.loads(mapped_json.read_text())['modules'], top, children)
    # One simulator half-cycle becomes 1/(2*f) seconds, rounded to femtoseconds.
    scale = 500_000_000 / mhz
    scaled_duration = round(duration * scale)
    with output.open('w') as stream:
        stream.write(f'(SAIFILE\n(SAIFVERSION "2.0")\n(DIRECTION "backward")\n(DESIGN "{top}")\n(DIVIDER /)\n(TIMESCALE 1 fs)\n(DURATION {scaled_duration})\n (INSTANCE {top}\n')
        for instance, group in sorted(groups.items()):
            if instance:
                stream.write(f'  (INSTANCE {instance}\n')
            stream.write('   (NET\n')
            for wire, values in sorted(group.items()):
                times = [round(value * scale) for value in values[:5]]
                times[0] += scaled_duration - sum(times)
                fields = ' '.join(f'({key} {value})' for key, value in zip(('T0','T1','TZ','TX','TB','TC'), (*times, values[5])))
                stream.write(f'    ({wire} {fields})\n')
            stream.write('   )\n')
            if instance:
                stream.write('  )\n')
        stream.write(' )\n)\n')
    return dict(source_scope='/'.join(next(iter(roots))), source_bits=source_bits,
                matched_bits=measured_bits, buffer_inverter_bits=inferred_bits,
                register_bits=len(register_bits),
                missing_registers=missing_registers,
                mapped_instances=len(groups)-1,
                duration_half_cycles=duration, duration_fs=scaled_duration, clock_mhz=mhz,
                note='RTL named nets only; OpenSTA propagates activity through unannotated mapped gates')


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('saif', type=Path)
    ap.add_argument('--netlist', required=True, type=Path)
    ap.add_argument('--scope', required=True)
    ap.add_argument('--top', required=True)
    ap.add_argument('--prefix', default='')
    ap.add_argument('--clock-mhz', required=True, type=float)
    ap.add_argument('--output', type=Path, required=True)
    ap.add_argument('--mapped-json', type=Path, help='Yosys JSON of the mapped netlist, for exact buffer/inverter activity transfer')
    ap.add_argument('--register-map', type=Path, help='Register identity map from cmu_power_prepare.py')
    args = ap.parse_args()
    result = extract(args.saif,args.netlist,args.scope,args.top,args.prefix,args.clock_mhz,args.output,args.mapped_json,args.register_map)
    args.output.with_suffix('.json').write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps(result))


if __name__ == '__main__':
    main()

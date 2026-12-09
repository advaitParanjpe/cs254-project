#!/usr/bin/env python3
"""Combine accepted logic reports and counted memory accesses without hiding boundaries."""
import argparse
from collections import defaultdict
import csv
import json
from pathlib import Path

from cmu_power_memory import bank_energy
from cmu_fused_compare import sha256


def summarize(analysis, activity, costs):
    result = json.loads((analysis/'results.json').read_text())
    capture = json.loads((activity/'manifest.json').read_text())
    if not result['complete'] or not capture['complete'] or result['capture_manifest_sha256'] != sha256(activity/'manifest.json'):
        raise ValueError('incomplete or mismatched measurement evidence')
    if result['cores'] != 4 or result['clock_mhz'] != 400:
        raise ValueError('the physical comparison requires four cores at 400 MHz')
    grouped = defaultdict(list)
    for record in result['records']:
        grouped[record['run']].append(record)
    backend = result['backend']
    units = 1 if backend == 'cmu' else 4
    idle = [rs for rs in grouped.values() if rs[0]['result']['mode'] == 'idle']
    if len(idle) != 1 or len(idle[0]) != units:
        raise ValueError('one complete initialized-idle capture is required')
    idle_mw = sum(r['power']['total_mw'] for r in idle[0])
    rows = []
    for run in capture['runs']:
        records = grouped[run['name']]
        if sorted(r['unit'] for r in records) != list(range(units)):
            raise ValueError('missing or duplicate accelerator instance')
        perf = run['result']
        duration_us = perf['activity_cycles'] / 400
        if any(r['mapping']['duration_fs'] != perf['activity_cycles'] * 2_500_000 for r in records):
            raise ValueError('logic and RAM windows disagree')
        ramfile = activity/(run['name']+'.ram.json')
        if sha256(ramfile) != run['files'][ramfile.name]:
            raise ValueError('RAM counter checksum mismatch')
        memory = bank_energy(json.loads(ramfile.read_text()), costs, duration_us)
        expected = dict(cmu_spad=4 if backend == 'cmu' else 0, cmu_acc=1 if backend == 'cmu' else 0, gpr=32, lmem=32)
        if {k:v['banks'] for k,v in memory.items()} != expected:
            raise ValueError('unexpected memory bank inventory')
        row = dict(backend=backend, mode=perf['mode'], m=perf['m'], k=perf['k'],
                   cycles=perf['cycles'], activity_cycles=perf['activity_cycles'], duration_us=duration_us,
                   logic_idle_mw=idle_mw)
        for field in ('internal_mw','switching_mw','leakage_mw','total_mw'):
            row['logic_'+field] = sum(r['power'][field] for r in records)
        row['logic_energy_nj'] = row['logic_total_mw'] * duration_us
        row['logic_above_idle_nj'] = (row['logic_total_mw']-idle_mw)*duration_us
        for kind, values in memory.items():
            for key, value in values.items():
                row[kind+'_'+key] = value
        row['memory_access_nj'] = sum(v['access_nj'] for v in memory.values())
        row['memory_leakage_nj'] = sum(v['leakage_nj'] for v in memory.values())
        row['memory_proxy_nj'] = row['memory_access_nj'] + row['memory_leakage_nj']
        row['mixed_node_component_nj'] = row['logic_energy_nj'] + row['memory_proxy_nj']
        row['mixed_node_component_mw'] = row['mixed_node_component_nj'] / duration_us
        row['annotated_pins'] = sum(r['annotated_pins'] for r in records)
        row['annotated_register_bits'] = sum(r['mapping']['register_bits'] for r in records)
        rows.append(row)
    return rows


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for name in ('cmu_analysis','wgmma_analysis','cmu_activity','wgmma_activity','memory','output'):
        ap.add_argument('--'+name.replace('_','-'), type=Path, required=True)
    args=ap.parse_args()
    costs=json.loads((args.memory/'costs.json').read_text())['costs']
    rows=[]
    for backend in ('cmu','wgmma'):
        rows.extend(summarize(getattr(args,backend+'_analysis'),getattr(args,backend+'_activity'),costs))
    if len(rows) != 22:
        raise ValueError('expected ten launch workloads and one idle capture per backend')
    args.output.mkdir(parents=True,exist_ok=True)
    with (args.output/'power_energy.csv').open('w') as stream:
        writer=csv.DictWriter(stream,fieldnames=list(rows[0]),lineterminator='\n')
        writer.writeheader(); writer.writerows(rows)
    (args.output/'power_energy.json').write_text(json.dumps(dict(
        logic_model='ASAP7 RVT TT 0.7 V 25 C, RTL activity, ideal clock and pre-layout wires',
        memory_model='CACTI 22 nm HP 0.8 V 300 K unscaled proxy, access plus leakage',
        boundary='Accelerator logic plus specified memories; excludes CPU logic, caches, DXA/socket, external DRAM and host',
        combined_interpretation='Illustrative mixed-node component estimate, not whole-system energy',
        rows=rows),indent=2)+'\n')
    print(f'Wrote {len(rows)} rows to {args.output}')


if __name__ == '__main__':
    main()

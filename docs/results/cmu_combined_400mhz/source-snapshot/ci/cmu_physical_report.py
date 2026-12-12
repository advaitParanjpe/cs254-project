#!/usr/bin/env python3
"""Make matched area, timing, RTL/SimX parity tables and physical-cost figures."""
import argparse
import csv
import json
from pathlib import Path
import re


def mapped_area(report, top):
    suffix = r" '\\?"+re.escape(top)+r"': ([\d.]+)"
    # A hierarchical stat also prints the root module's own area without children.
    match = re.search(r'Chip area for top module'+suffix, report)
    if match is None:
        match = re.search(r'Chip area for module'+suffix, report)
    if match is None:
        raise ValueError('mapped top-module area missing: '+top)
    return float(match[1])


def write_csv(path, rows):
    with path.open('w') as stream:
        writer = csv.DictWriter(stream, fieldnames=list(rows[0]), lineterminator='\n')
        writer.writeheader()
        writer.writerows(rows)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for name in ('synthesis', 'cmu_activity', 'wgmma_activity', 'simx_results', 'output'):
        ap.add_argument('--' + name.replace('_', '-'), type=Path, required=True)
    ap.add_argument('--tcu-synthesis', type=Path, help='separate provenance-verified baseline synthesis')
    ap.add_argument('--cmu-simx-results', type=Path, help='fresh optimized SimX results')
    ap.add_argument('--allow-timing-failure', action='store_true')
    ap.add_argument('--no-plot', action='store_true')
    args = ap.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    manifest = json.loads((args.synthesis/'manifest.json').read_text())
    if not manifest['complete'] or manifest['clock_mhz'] != 400:
        raise ValueError('complete 400 MHz synthesis required')
    area = []
    for backend, target, units in [('cmu', 'cmu_core', 1), ('wgmma', 'tcu_physical', 4)]:
        directory = args.tcu_synthesis if backend == 'wgmma' and args.tcu_synthesis else args.synthesis
        target_manifest = json.loads((directory/'manifest.json').read_text())
        if not target_manifest['complete'] or target_manifest['clock_mhz'] != 400:
            raise ValueError('incomplete target synthesis')
        report = (directory/target/'stat_lib.rpt').read_text()
        logic = mapped_area(report, target_manifest['targets'][target]['top'])
        report = (directory/target/'sram_area.rpt').read_text()
        sram = float(re.search(r'TOTAL SRAM ESTIMATED AREA: ([\d.]+)', report)[1]) * units
        local = 4 * 8 * (32 * 1024 * .1 + 100)
        slack = target_manifest['targets'][target]['slack_ns']
        if slack < 0 and not args.allow_timing_failure:
            raise ValueError('400 MHz setup failure')
        area.append(dict(backend=backend, units=units, logic_per_unit_um2=logic,
                         logic_um2=logic*units, dedicated_sram_um2=sram,
                         local_memory_um2=local, total_excluding_rf_cores_caches_um2=logic*units+sram+local,
                         clock_mhz=400, setup_slack_ns=slack))
    write_csv(args.output/'area_timing.csv', area)
    previous = {(r['backend'], int(r['m']), int(r['k'])): r
                for r in csv.DictReader(args.simx_results.open()) if r['cores'] == '4'}
    if args.cmu_simx_results:
        for row in csv.DictReader(args.cmu_simx_results.open()):
            if row['driver'] == 'simx':
                previous[('cmu', int(row['m']), int(row['k']))] = row
    parity = []
    for backend in ('cmu', 'wgmma'):
        capture = json.loads((getattr(args, backend+'_activity')/'manifest.json').read_text())
        if not capture['complete']:
            raise ValueError('capture incomplete')
        for run in capture['runs']:
            result = run['result']
            if result['mode'] != 'launch':
                continue
            old = previous[(backend, result['m'], result['k'])]
            instructions_match = result['instructions'] == int(old['instructions'])
            gap = abs(int(old['cycles'])-result['cycles']) / result['cycles'] * 100
            if not instructions_match or gap > 5:
                raise ValueError('refreshed RTL differs from the matched SimX study')
            parity.append(dict(backend=backend, m=result['m'], k=result['k'],
                               instructions=result['instructions'], simx_cycles=int(old['cycles']),
                               rtl_cycles=result['cycles'], gap_percent=gap))
    if len(parity) != 20:
        raise ValueError('expected twenty matched RTL launch checks')
    write_csv(args.output/'rtl_simx_parity.csv', parity)
    if args.no_plot:
        print(f'Wrote area/timing and {len(parity)} parity checks; maximum gap {max(r["gap_percent"] for r in parity):.3f}%')
        return
    import matplotlib
    matplotlib.use('Agg')
    import matplotlib.pyplot as plt
    import numpy as np
    rows = list(csv.DictReader((args.output/'power_energy.csv').open()))
    rows = [r for r in rows if r['mode'] == 'launch']
    shapes = [(int(r['m']), int(r['k'])) for r in rows if r['backend'] == 'cmu']
    keyed = {(r['backend'], int(r['m']), int(r['k'])): r for r in rows}
    fig, axes = plt.subplots(3, 1, figsize=(12, 10), sharex=True, layout='constrained')
    x = np.arange(len(shapes)); width = .36
    for backend, color, offset, label in [('cmu', '#176B87', -.19, 'CMU'), ('wgmma', '#C96D28', .19, '4× TFR')]:
        selected = [keyed[(backend, m, k)] for m, k in shapes]
        for ax, field, scale in [(axes[0], 'logic_total_mw', 1), (axes[1], 'logic_energy_nj', .001),
                                 (axes[2], 'memory_proxy_nj', .001)]:
            ax.bar(x+offset, [float(r[field])*scale for r in selected], width, color=color, label=label)
    for ax in axes:
        ax.set_axisbelow(True); ax.grid(axis='y', alpha=.25)
        ax.spines[['top', 'right']].set_visible(False)
    axes[0].set_ylabel('Logic active power (mW)')
    axes[0].set_title('400 MHz component estimates · four cores · equal installed MAC capacity', loc='left', fontweight='bold')
    axes[0].legend(frameon=False)
    axes[1].set_ylabel('Logic launch energy (µJ)'); axes[1].set_yscale('log')
    axes[2].set_ylabel('Memory proxy energy (µJ)'); axes[2].set_yscale('log')
    axes[2].set_xticks(x, [f'{m}×{k}' for m, k in shapes]); axes[2].set_xlabel('M × K (both output widths = 64)')
    fig.supxlabel('Logic: ASAP7, 0.7 V. Memories: unscaled CACTI 22 nm, 0.8 V; access + leakage.\nCPU logic, caches, shared DXA/socket and DRAM excluded. Pre-layout estimates.', fontsize=10)
    svg = args.output/'physical-costs.svg'
    fig.savefig(svg)
    svg.write_text('\n'.join(line.rstrip() for line in svg.read_text().splitlines())+'\n')
    fig.savefig(args.output/'physical-costs.png', dpi=180)
    print(f'Wrote area/timing, {len(parity)} parity checks and figures; maximum cycle gap {max(r["gap_percent"] for r in parity):.3f}%')


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""Produce three-way presentation values from verified physical-study tables."""
import argparse
import csv
import json
from pathlib import Path

from cmu_fused_compare import DECODE_SHAPES, sha256
from cmu_physical_report import write_csv


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--baseline',type=Path,required=True)
    ap.add_argument('--optimized',type=Path,required=True)
    ap.add_argument('--output',type=Path,required=True)
    args = ap.parse_args()
    args.output.mkdir(parents=True,exist_ok=True)
    old_area = list(csv.DictReader((args.baseline/'area_timing.csv').open()))
    new_area = list(csv.DictReader((args.optimized/'area_timing.csv').open()))
    old_energy = list(csv.DictReader((args.baseline/'power_energy.csv').open()))
    new_energy = list(csv.DictReader((args.optimized/'power_energy.csv').open()))
    groups = [('four_unit_baseline','wgmma',old_area,old_energy),
              ('original_cmu','cmu',old_area,old_energy),
              ('optimized_cmu','cmu',new_area,new_energy)]
    areas,energy = [],[]
    for design,backend,ar,en in groups:
        area = [r for r in ar if r['backend']==backend]
        rows = [r for r in en if r['backend']==backend]
        if len(area)!=1 or len(rows)!=11:
            raise ValueError('missing design rows: '+design)
        if {(int(r['m']),int(r['k'])) for r in rows if r['mode']=='launch'} != set(DECODE_SHAPES):
            raise ValueError('shape mismatch: '+design)
        validated = float(area[0]['setup_slack_ns']) >= 0
        areas.append(dict(design=design,timing_validated=validated,**area[0]))
        for row in rows:
            separate = {key:value for key,value in row.items() if not key.startswith('mixed_node_component_')}
            energy.append(dict(design=design,timing_validated=validated,**separate))
    write_csv(args.output/'comparison_area_timing.csv',areas)
    write_csv(args.output/'comparison_power_energy.csv',energy)
    identity = ('design','timing_validated','mode','m','k','cycles','activity_cycles','duration_us')
    views = {
        'logic_power_energy.csv': [key for key in energy[0] if key.startswith('logic_') or key.startswith('annotated_')],
        'memory_access_counts.csv': [key for key in energy[0] if key.endswith(('_reads','_writes','_banks'))],
        'memory_energy_proxy.csv': [key for key in energy[0] if key.endswith(('_access_nj','_leakage_nj')) and not key.startswith('logic_')] + ['memory_proxy_nj'],
    }
    for filename, fields in views.items():
        write_csv(args.output/filename,[{key:row[key] for key in (*identity,*fields)} for row in energy])
    table = {(r['design'],int(r['m']),int(r['k'])):r for r in energy if r['mode']=='launch'}
    concise=[]
    for m,k in DECODE_SHAPES:
        row=dict(m=m,k=k)
        for design,_,_,_ in groups:
            r=table[design,m,k]
            for field in ('cycles','activity_cycles','duration_us','logic_total_mw','logic_energy_nj','logic_above_idle_nj','memory_proxy_nj'):
                row[design+'_'+field]=float(r[field]) if field not in ('cycles','activity_cycles') else int(r[field])
        row['optimized_speedup_over_original_rtl']=int(table['original_cmu',m,k]['cycles'])/int(table['optimized_cmu',m,k]['cycles'])
        row['optimized_speedup_over_baseline_rtl']=int(table['four_unit_baseline',m,k]['cycles'])/int(table['optimized_cmu',m,k]['cycles'])
        concise.append(row)
    write_csv(args.output/'presentation_values.csv',concise)
    lines=['Combined CMU physical results at 400 MHz (2.5 ns)',
           'Order throughout: four-unit WGMMA/TFR baseline / original CMU / optimized CMU.',
           'Optimized: WRITE_WINDOW=8, PREFETCH_ENABLE, EPILOGUE_ENABLE; four cores, 8 threads and 8 warps/core, single issue, 32 KiB local/core, L2/L3 disabled.',
           'All designs install 256 FP16 MAC/cycle. Gross logic energy covers the entire RTL launch; idle-subtracted energy is separately tabulated.', '']
    for field,label in [('logic_um2','Mapped logic area (um^2)'),('dedicated_sram_um2','Dedicated SRAM area proxy (um^2)'),
                        ('local_memory_um2','Local SRAM area proxy (um^2)'),('total_excluding_rf_cores_caches_um2','Logic plus dedicated/local SRAM proxy (um^2)'),('setup_slack_ns','400 MHz setup slack (ns)')]:
        lines.append(label+': '+' / '.join(f'{float(r[field]):.6f}' for r in areas))
    idle={r['design']:r for r in energy if r['mode']=='idle'}
    lines+=['Initialized idle logic power (mW): '+' / '.join(f'{float(idle[d]["logic_total_mw"]):.6f}' for d,_,_,_ in groups),'',
            'M/K | baseline / original / optimized logic power (mW) | gross logic energy (uJ) | separate memory proxy (uJ)']
    for m,k in DECODE_SHAPES:
        columns=[]
        for field,scale in [('logic_total_mw',1),('logic_energy_nj',.001),('memory_proxy_nj',.001)]:
            columns.append(' / '.join(f'{float(table[d,m,k][field])*scale:.6f}' for d,_,_,_ in groups))
        lines.append(f'{m}/{k} | '+' | '.join(columns))
    wins={d:sum(float(table['optimized_cmu',m,k]['logic_energy_nj'])<float(table[d,m,k]['logic_energy_nj']) for m,k in DECODE_SHAPES) for d in ('four_unit_baseline','original_cmu')}
    lines+=['',f'Optimized gross logic energy is lower in {wins["four_unit_baseline"]}/10 shapes versus the four-unit baseline and {wins["original_cmu"]}/10 versus original CMU.',
            'Timing status: '+('all three pass component setup at 400 MHz.' if all(r['timing_validated'] for r in areas) else 'at least one design fails; its 400 MHz power/energy is diagnostic normalization, not timing-validated operation.'),
            'Constraints: 0.05 ns uncertainty, 0.125 ns I/O delays, ideal clocks, zero external output load. The CMU critical path remains between adjacent array PEs.',
            'Limits: pre-layout ASAP7 RVT TT logic at 0.7 V, 25 C; SRAM access timing is blackboxed. No routed parasitics, physical clock tree, or gate-delay glitches.',
            'Memory energy is a separate unscaled CACTI 22-nm HP, 0.8-V, 300-K access-plus-leakage proxy. Memory area is 0.1 um^2/bit plus 100 um^2/macro, without port penalties.',
            'Excluded: CPU logic, caches, shared DXA/socket logic, external DRAM and host transfers. Area also excludes RF; memory-energy proxy includes RF. Do not claim whole-chip or single-process combined energy.',
            'Original CMU and WGMMA scalar activation arithmetic is outside the accelerator-logic boundary; the optimized hardware epilogue is included. CPU arithmetic energy savings are therefore not measured.',
            'All variants validate the same H/P/Y outputs. WGMMA retains its established 32-row padding; CMU executes the requested M rows. H/P exports remain timed.',
            'Simulated whole launches include timed H/P validation exports and accelerator idle time. DRAM and core time axes are normalized together; no fixed-speed HBM claim.',
            'Presentation was not edited. Exact unrounded values and idle-subtracted energy are in the CSV files.']
    (args.output/'presentation_summary.txt').write_text('\n'.join(lines)+'\n')
    provenance={str(p):sha256(p) for root in (args.baseline,args.optimized) for p in (root/'area_timing.csv',root/'power_energy.csv')}
    (args.output/'comparison_provenance.json').write_text(json.dumps(provenance,indent=2)+'\n')
    print('Wrote three area/timing rows, 33 power/energy rows and ten presentation rows.')


if __name__ == '__main__':
    main()

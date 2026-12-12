#!/usr/bin/env python3
"""Audit the combined CMU's synthesized state, exercised features and timing parity."""
import argparse
import csv
import json
from pathlib import Path
import re
import subprocess

from cmu_fused_compare import DECODE_SHAPES, sha256, workload_result
from cmu_power_activity import check_cmu_counts
from cmu_power_prepare import graph_signature
from cmu_power_saif import activities


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for name in ('synthesis_build', 'activity', 'simx', 'prepared', 'output'):
        ap.add_argument('--'+name.replace('_', '-'), type=Path, required=True)
    args = ap.parse_args()
    source = Path(__file__).resolve().parent.parent
    out = args.synthesis_build/'hw/syn/yosys/physical_cmu_core_VX_cmu_core_top/out'
    before = json.loads((out/'VX_cmu_core_top.json').read_text())
    mapped = json.loads((out/'VX_cmu_core_top_mapped.json').read_text())
    prepared = json.loads((args.prepared/'input.json').read_text())
    if graph_signature(mapped) != graph_signature(prepared):
        raise ValueError('power preparation changed electrical connectivity')
    registers = json.loads((args.prepared/'registers.json').read_text())
    aliases = registers['aliases']['VX_cmu_core_top']
    names = before['modules']['VX_cmu_core_top']['netnames']
    fields = ['cmu.engine.g_epilogue.epilogue.'+n for n in ('state','beat','line','index','dst')]
    fields += ['cmu.write_window.outstanding']
    retained = {}
    for field in fields:
        width = len(names[field]['bits'])
        targets = {a['wire'] for name, items in aliases.items()
                   if name == field or name.startswith(field+'[') for a in items}
        if not targets:
            raise ValueError('optimized mapped state absent: '+field)
        retained[field] = dict(pre_mapping_width=width, mapped_register_bits=len(targets))
    if retained['cmu.write_window.outstanding']['pre_mapping_width'] != 4 or retained['cmu.write_window.outstanding']['mapped_register_bits'] != 4:
        raise ValueError('eight-entry output window not synthesized')
    log = (args.synthesis_build/'physical/cmu_core/synthesis.log').read_text()
    command = next(line for line in log.splitlines() if '/gen_sources.sh ' in line)
    defines = ' '.join(re.findall(r'(?<!\S)-D\S+', command))
    resolved = subprocess.check_output(['python3', str(source/'ci/gen_config.py'),
                                       '--config='+str(source/'VX_config.toml'), '--cflags='+defines], text=True)
    required = {'VX_CFG_CMU_WRITE_WINDOW':8, 'VX_CFG_CMU_PREFETCH_ENABLED':1,
                'VX_CFG_CMU_EPILOGUE_ENABLED':1, 'VX_CFG_NUM_CORES':4, 'VX_CFG_SOCKET_SIZE':4,
                'VX_CFG_NUM_THREADS':8, 'VX_CFG_NUM_WARPS':8, 'VX_CFG_ISSUE_WIDTH':1,
                'VX_CFG_LMEM_LOG_SIZE':15, 'VX_CFG_L2_ENABLED':0, 'VX_CFG_L3_ENABLED':0}
    capture = json.loads((args.activity/'manifest.json').read_text())
    simx = json.loads((args.simx/'manifest.json').read_text())
    if not capture['complete'] or capture.get('cmu_variant') != 'combined' or not simx['complete'] or simx['variant'] != 'combined':
        raise ValueError('incomplete combined experiments')
    stamp = (args.activity/'config.stamp').read_text()
    for context, text in [('synthesis', resolved), ('activity/workload', stamp), ('simx', (args.simx/'simx-config.stamp').read_text())]:
        for name, value in required.items():
            actual = set(re.findall(r'(?:^|\s)-D'+name+r'=(\S+)', text))
            if actual != {str(value)}:
                raise ValueError(f'{context}: {name}: {actual} != {value}')
    for manifest, field in [(capture, 'source_files'), (simx, 'source_hashes')]:
        for name, digest in manifest[field].items():
            if sha256(source/name) != digest:
                raise ValueError('source changed since capture: '+name)
    sx = {(int(r['m']),int(r['k'])):r for r in csv.DictReader((args.simx/'results.csv').open()) if r['driver']=='simx'}
    if set(sx) != set(DECODE_SHAPES):
        raise ValueError('missing SimX shape')
    parity, activity = [], []
    for run in capture['runs']:
        for name, digest in run['files'].items():
            if sha256(args.activity/name) != digest:
                raise ValueError('capture hash mismatch: '+name)
        result = run['result']
        m,k = result['m'], result['k']
        measured = workload_result((args.activity/(run['name']+'.log')).read_text(),'cmu',m,k,4,256,epilogue=True)
        if any(result[key] != value for key,value in measured.items()):
            raise ValueError('raw RTL counters disagree')
        if result['mode'] != 'launch':
            continue
        check_cmu_counts(json.loads((args.activity/(run['name']+'.ram.json')).read_text()),m,k,epilogue=True)
        pair = sx[m,k]
        gap = abs(int(pair['cycles'])-result['cycles'])/result['cycles']*100
        if int(pair['instructions']) != result['instructions'] or gap > 5:
            raise ValueError('combined parity failure')
        parity.append(dict(m=m,k=k,instructions=result['instructions'],simx_cycles=int(pair['cycles']),
                           rtl_cycles=result['cycles'],gap_percent=gap))
        signals = {}
        for scope, name, values, duration in activities(args.activity/(run['name']+'.saif.gz'), ('cmu','cmu')):
            full = '.'.join((*scope,name))
            if full.endswith(('.g_epilogue.epilogue.busy','.frontend.prefetch_valid')) or '.write_window.outstanding[' in full:
                signals[full] = dict(t1_half_cycles=values[1],transitions=values[5],duration_half_cycles=duration)
        for suffix in ('.g_epilogue.epilogue.busy','.frontend.prefetch_valid'):
            if not any(n.endswith(suffix) and r['t1_half_cycles'] > 0 and r['transitions'] > 0 for n,r in signals.items()):
                raise ValueError('feature not exercised: '+suffix)
        if not any('.write_window.outstanding[' in n and not n.endswith('[0]') and r['t1_half_cycles'] > 0 for n,r in signals.items()):
            raise ValueError('multiple outstanding output readbacks not observed')
        activity.append(dict(m=m,k=k,signals=signals))
    if {(r['m'],r['k']) for r in parity} != set(DECODE_SHAPES):
        raise ValueError('missing RTL shape')
    args.output.mkdir(parents=True,exist_ok=True)
    (args.output/'resolved-synthesis-defines.txt').write_text(resolved)
    result = dict(complete=True,required_features=required,retained_state=retained,
                  mapping_counts=registers['counts'],synthesis_graph_sha256=graph_signature(mapped),
                  parity=parity,feature_activity=activity,
                  source_revision=capture['revision'],capture_manifest_sha256=sha256(args.activity/'manifest.json'),
                  simx_manifest_sha256=sha256(args.simx/'manifest.json'))
    (args.output/'combined-audit.json').write_text(json.dumps(result,indent=2)+'\n')
    print(f'PASS: combined state retained, all features exercised in ten shapes, exact instructions and maximum parity gap {max(r["gap_percent"] for r in parity):.3f}%.')


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""Generate explicitly unscaled CACTI 22 nm SRAM/RF proxy costs."""
import argparse
import json
from pathlib import Path
import re
import subprocess

GEOMETRIES = {
    'cmu_spad': dict(width=256, depth=512, rw=1, rd=0, wr=0),
    'cmu_acc': dict(width=512, depth=512, rw=0, rd=1, wr=1),
    'gpr': dict(width=256, depth=64, rw=0, rd=1, wr=1),
    'lmem': dict(width=32, depth=1024, rw=1, rd=0, wr=0),
}


def category(path):
    if '.engine.datapath.spad.' in path:
        return 'cmu_spad'
    if '.engine.datapath.acc.' in path:
        return 'cmu_acc'
    if path.endswith('.gpr_ram'):
        return 'gpr'
    if path.endswith('.lmem_store'):
        return 'lmem'
    return None


def parse_cost(text):
    result = {}
    for key, pattern in {
        'read_nj': r'Total dynamic read energy per access \(nJ\): ([\d.eE+-]+)',
        'write_nj': r'Total dynamic write energy per access \(nJ\): ([\d.eE+-]+)',
        'leakage_mw': r'Total leakage power of a bank \(mW\): ([\d.eE+-]+)',
        'gate_leakage_mw': r'Total gate leakage power of a bank \(mW\): ([\d.eE+-]+)',
        'access_ns': r'Access time \(ns\): ([\d.eE+-]+)',
    }.items():
        match = re.search(pattern, text)
        if not match:
            raise ValueError(f'missing CACTI {key}')
        result[key] = float(match[1])
        if result[key] <= 0:
            raise ValueError(f'invalid CACTI {key}')
    return result


def bank_energy(banks, costs, duration_us):
    result = {key: dict(reads=0, writes=0, banks=0, access_nj=0.0, leakage_nj=0.0) for key in GEOMETRIES}
    for bank in banks:
        kind = category(bank['path'])
        if kind is None:
            continue
        geometry = GEOMETRIES[kind]
        if (bank['width'],bank['depth']) != (geometry['width'],geometry['depth']):
            raise ValueError(f'unmodeled bank geometry: {bank}')
        row, cost = result[kind], costs[kind]
        row['reads'] += bank['reads']; row['writes'] += bank['writes']; row['banks'] += 1
        # One masked write costs a full bank-word access; no byte-mask discount.
        row['access_nj'] += bank['reads']*cost['read_nj'] + bank['writes']*cost['write_nj']
        row['leakage_nj'] += duration_us*(cost['leakage_mw'] + cost['gate_leakage_mw'])
    return result


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--cacti', required=True, type=Path, help='CACTI source/build directory')
    ap.add_argument('--output', required=True, type=Path)
    args = ap.parse_args()
    root = args.cacti.resolve()
    output = args.output.resolve(); output.mkdir(parents=True, exist_ok=False)
    template = (root/'cache.cfg').read_text()
    costs = {}
    for kind, g in GEOMETRIES.items():
        settings = {'-size (bytes)':g['width']*g['depth']//8, '-block size (bytes)':g['width']//8,
                    '-associativity':1, '-read-write port':g['rw'], '-exclusive read port':g['rd'],
                    '-exclusive write port':g['wr'], '-UCA bank count':1, '-technology (u)':0.022,
                    '-output/input bus width':g['width'], '-operating temperature (K)':300,
                    '-cache type':'"ram"', '-Add ECC':'- "false"'}
        text = template
        for key, value in settings.items():
            text, n = re.subn('^'+re.escape(key)+r'\s+[^\n]*', f'{key} {value}', text, flags=re.M)
            if n != 1:
                raise ValueError(f'CACTI template key missing or duplicated: {key}')
        config = output/(kind+'.cfg'); config.write_text(text)
        logfile = output/(kind+'.log')
        with logfile.open('w') as log:
            subprocess.run([str(root/'cacti'), '-infile', str(config)], cwd=root, stdout=log, stderr=subprocess.STDOUT, check=True)
        costs[kind] = dict(**g, **parse_cost(logfile.read_text()))
    result = dict(technology_nm=22, supply_v=0.8, temperature_k=300, cell='itrs-hp', ecc=False,
                  source='https://github.com/HewlettPackard/cacti',
                  revision=subprocess.check_output(['git','-C',str(root),'rev-parse','HEAD'],text=True).strip(),
                  interpretation='Unscaled 22 nm proxy; not an ASAP7 macro characterization', costs=costs)
    (output/'costs.json').write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps(result,indent=2))


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""Verify the complete result-directory manifest and optional detailed EDA archive."""
import argparse
import csv
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys


def digest(path):
    result = hashlib.sha256()
    with path.open('rb') as stream:
        for data in iter(lambda: stream.read(4 * 1024 * 1024), b''):
            result.update(data)
    return result.hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--eda-evidence', action='store_true', help='also regenerate the archived optimized/baseline energy table without EDA tools')
    ap.add_argument('--sta', type=Path, help='also replay one archived launch per backend using this OpenSTA executable')
    args = ap.parse_args()
    root = Path(__file__).resolve().parent
    manifest = json.loads((root/'checksums.json').read_text())
    for name, expected in manifest.items():
        if digest(root/name) != expected:
            raise ValueError('file checksum mismatch: '+name)
    rows = list(csv.DictReader((root/'comparison_power_energy.csv').open()))
    designs = {'four_unit_baseline', 'original_cmu', 'optimized_cmu'}
    if len(rows) != 33 or {r['design'] for r in rows} != designs:
        raise ValueError('comparison table incomplete')
    for row in rows:
        duration = int(row['activity_cycles']) / 400
        equations = {
            'duration_us': duration,
            'logic_energy_nj': float(row['logic_total_mw']) * duration,
            'logic_above_idle_nj': (float(row['logic_total_mw']) - float(row['logic_idle_mw'])) * duration,
            'memory_proxy_nj': float(row['memory_access_nj']) + float(row['memory_leakage_nj']),
        }
        for field, expected in equations.items():
            if not math.isclose(float(row[field]), expected, rel_tol=1e-12, abs_tol=1e-8):
                raise ValueError('accounting mismatch: '+field)
    table = {(r['design'],r['mode'],int(r['m']),int(r['k'])):r for r in rows}
    for design, location, unit_count in [('four_unit_baseline','baseline/power/wgmma',4),
                                          ('optimized_cmu','power-optimized',1)]:
        analysis = json.loads((root/location/'results.json').read_text())
        if not analysis['complete'] or len(analysis['records']) != 11*unit_count:
            raise ValueError('missing per-unit power records')
        grouped = {}
        for record in analysis['records']:
            result = record['result']
            key = (design,result['mode'],result['m'],result['k'])
            grouped.setdefault(key,[]).append(record)
            if record['mapping']['missing_registers']:
                raise ValueError('missing named-state annotation')
            if record['mapping']['duration_half_cycles'] != 2*result['activity_cycles']:
                raise ValueError('power and capture durations differ')
        for key, records in grouped.items():
            if {r['unit'] for r in records} != set(range(unit_count)):
                raise ValueError('baseline unit omitted')
            power = sum(r['power']['total_mw'] for r in records)
            if not math.isclose(power,float(table[key]['logic_total_mw']),rel_tol=1e-12):
                raise ValueError('per-unit power aggregation mismatch')
    optimized = json.loads((root/'power-optimized/results.json').read_text())
    if not optimized['timing_validated'] or optimized['setup_slack_ns'] < 0:
        raise ValueError('optimized timing not validated')
    probe = json.loads((root/'independent-power-probe/power.json').read_text())
    first = next(r for r in optimized['records'] if r['name']=='cmu-launch-m1-k64-unit0')
    if probe != first['power']:
        raise ValueError('independent power replay mismatch')
    audit = json.loads((root/'validation/combined-audit.json').read_text())
    if not audit['complete'] or len(audit['parity']) != 10 or max(r['gap_percent'] for r in audit['parity']) > 5:
        raise ValueError('combined validation incomplete')
    print(f'PASS: {len(manifest)} directory files match SHA256; 33 rows have consistent separate logic/memory accounting; combined validation passes.', flush=True)
    if args.eda_evidence or args.sta:
        command = [sys.executable, str(root/'source-snapshot/ci/cmu_physical_verify.py'), str(root)]
        if args.sta:
            command += ['--sta', str(args.sta.resolve())]
        subprocess.run(command, check=True)


if __name__ == '__main__':
    main()

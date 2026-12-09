#!/usr/bin/env python3
"""Measure one isolated CMU optimization build; run from a configured build directory."""
import argparse
import csv
import datetime
import json
import os
from pathlib import Path
import re
import subprocess

from cmu_fused_compare import DECODE_SHAPES, parse_result, profile, sha256, shape, validate_build

VARIANTS = {
    'baseline': '',
    'write-window': '-DVX_CFG_CMU_WRITE_WINDOW=8',
    'prefetch': '-DVX_CFG_CMU_PREFETCH_ENABLE',
    'epilogue': '-DVX_CFG_CMU_EPILOGUE_ENABLE',
    'combined': '-DVX_CFG_CMU_WRITE_WINDOW=8 -DVX_CFG_CMU_PREFETCH_ENABLE -DVX_CFG_CMU_EPILOGUE_ENABLE',
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--variant', choices=VARIANTS, required=True)
    parser.add_argument('--drivers', nargs='+', choices=['simx', 'rtlsim', 'xrt'], default=['simx'])
    parser.add_argument('--shapes', nargs='+', type=shape, default=DECODE_SHAPES)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    config_file = Path('config.mk')
    if not config_file.exists() or not Path('ci/blackbox.sh').exists():
        parser.error('run from a configured build directory')
    if len(set(args.drivers)) != len(args.drivers) or len(set(args.shapes)) != len(args.shapes):
        parser.error('drivers and shapes must be unique')
    source = Path(re.search(r'^VORTEX_HOME\s*\?=\s*(.+)$', config_file.read_text(), re.M)[1])
    base, _ = profile('wgmma-equal-mac', 4)
    configs = base + ' -DVX_CFG_EXT_CMU_ENABLE ' + VARIANTS[args.variant]
    marker = Path('cmu-optimization-variant')
    if marker.exists() and marker.read_text() != configs:
        parser.error('use a separate build directory for each variant')
    marker.write_text(configs)
    args.output.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, OBJCACHE='', CONFIGS=configs)
    manifest = dict(schema=1, complete=False, variant=args.variant, configs=configs,
                    timestamp=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                    revision=subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip(),
                    status=subprocess.check_output(['git', '-C', str(source), 'status', '--short'], text=True),
                    build_config=config_file.read_text(), commands=[],
                    window='whole device launch, H/P validation exports included; no warmup',
                    physical_cost='area, power and frequency not measured')
    (args.output / 'source.diff').write_text(subprocess.check_output(['git', '-C', str(source), 'diff', 'HEAD'], text=True))
    files = ['VX_config.toml', 'VX_types.toml', 'VERSION', 'ci/cmu_optimization_compare.py',
             'ci/cmu_fused_compare.py', 'sw/kernel/include/vx_cmu.h']
    for directory in ['hw/rtl/cmu', 'sim/simx/cmu', 'tests/regression/cmu_fused']:
        files.extend(str(p.relative_to(source)) for p in (source / directory).rglob('*') if p.is_file())
    manifest['source_hashes'] = {f: sha256(source / f) for f in sorted(files)}
    manifest['source_diff_sha256'] = sha256(args.output / 'source.diff')
    for relative in subprocess.check_output(['git', '-C', str(source), 'ls-files', '--others', '--exclude-standard'], text=True).splitlines():
        if relative in files:
            destination = args.output / 'new_sources' / relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes((source / relative).read_bytes())
    rows = []
    def save():
        (args.output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
        if rows:
            with (args.output / 'results.csv').open('w') as output:
                writer = csv.DictWriter(output, fieldnames=list(rows[0]))
                writer.writeheader()
                writer.writerows(rows)
    save()
    for driver in args.drivers:
        for m, k in args.shapes:
            command = ['bash', 'ci/blackbox.sh', f'--driver={driver}', '--app=cmu_fused',
                       f'--args=-m{m} -k{k}', '--perf=7']
            log_path = args.output / f'{driver}-m{m}-k{k}.log'
            run = dict(argv=command, log=log_path.name)
            manifest['commands'].append(run)
            save()
            print(f'{args.variant} {driver} M={m} K={k}', flush=True)
            with log_path.open('w') as log:
                subprocess.run(command, env=env, stdout=log, stderr=subprocess.STDOUT, check=True)
            app = Path('tests/regression/cmu_fused')
            stamp = (app / 'config.stamp').read_text()
            validate_build(stamp, configs, 'cmu')
            expected_features = {
                'VX_CFG_CMU_WRITE_WINDOW': 8 if args.variant in ('write-window', 'combined') else 1,
                'VX_CFG_CMU_PREFETCH_ENABLED': int(args.variant in ('prefetch', 'combined')),
                'VX_CFG_CMU_EPILOGUE_ENABLED': int(args.variant in ('epilogue', 'combined')),
            }
            for name, value in expected_features.items():
                found = set(re.findall(r'(?:^|\s)-D' + name + r'=(\d+)(?=\s|$)', stamp))
                if found != {str(value)}:
                    raise ValueError(f'compiled feature mismatch: {name}: {found} != {value}')
            stamp_path = args.output / f'{driver}-config.stamp'
            stamp_path.write_text(stamp)
            log = log_path.read_text()
            expected_banner = f'CMU fused MLP: M={m} K={k} hidden=64 N=64, ReLU and FP16 intermediate'
            if expected_banner not in log or f'PASSED: {m*64} output elements, 0 errors' not in log:
                raise ValueError('wrong workload identity')
            result = parse_result(log)
            payload = m*64*(6 if args.variant in ('epilogue', 'combined') else 12)
            if result['materialized_rows'] != m or result['materialized_intermediate_bytes'] != payload:
                raise ValueError('unexpected intermediate payload')
            rows.append(dict(variant=args.variant, driver=driver, m=m, k=k, **result))
            run.update(log_sha256=sha256(log_path), kernel_sha256=sha256(app / 'kernel.vxbin'),
                       config_sha256=sha256(stamp_path))
            save()
    parity = []
    if 'simx' in args.drivers and 'rtlsim' in args.drivers:
        for m, k in args.shapes:
            pair = {r['driver']: r for r in rows if r['m'] == m and r['k'] == k}
            simx, rtl = pair['simx'], pair['rtlsim']
            gap = abs(simx['cycles'] - rtl['cycles']) / rtl['cycles']
            parity.append(dict(m=m, k=k, cycle_gap=gap,
                               passed=simx['instructions'] == rtl['instructions'] and gap <= 0.05))
        manifest['parity'] = parity
    manifest['complete'] = True
    save()
    if any(not p['passed'] for p in parity):
        raise SystemExit('timing parity failed (unchanged 5% limit); inspect manifest')


if __name__ == '__main__':
    main()

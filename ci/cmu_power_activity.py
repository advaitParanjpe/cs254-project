#!/usr/bin/env python3
"""Capture launch/idle SAIF and bank accesses from the integrated RTL workload."""
import argparse
import csv
import gzip
import json
import os
from pathlib import Path
import re
import subprocess

from cmu_fused_compare import DECODE_SHAPES, profile, shape, sha256, validate_build, workload_result
from cmu_optimization_compare import VARIANTS


def memory_counts(log):
    banks = []
    pattern = r'^POWER_RAM: (\S+) ((?:\w+=\d+\s*)+)$'
    for path, fields in re.findall(pattern, log, re.M):
        row = {name: int(value) for name, value in re.findall(r'(\w+)=(\d+)', fields)}
        row['path'] = path.removesuffix('.power_monitor')
        banks.append(row)
    if not banks or len({r['path'] for r in banks}) != len(banks):
        raise ValueError('missing or duplicated RAM bank counters')
    return banks


def check_cmu_counts(banks, m, k, epilogue=False):
    spad = [b for b in banks if '.engine.datapath.spad.' in b['path']]
    acc = [b for b in banks if '.engine.datapath.acc.' in b['path']]
    if len(spad) != 4 or len(acc) != 1:
        raise ValueError('CMU SRAM bank geometry changed')
    chunks = k // 16 + 4
    expected = (4 * (m + 16) * chunks, 4 * m * (chunks + int(epilogue)), 4 * m * chunks)
    actual = (sum(b['reads'] for b in spad), acc[0]['reads'], acc[0]['writes'])
    if actual != expected:
        raise ValueError(f'CMU access count mismatch: {actual} != {expected}')
    if epilogue:
        writes = sum(b['writes'] for b in spad)
        expected_writes = 4 * (m + 64) * (k // 64 + 1)
        if writes != expected_writes:
            raise ValueError(f'CMU operand write count mismatch: {writes} != {expected_writes}')


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--backend', choices=['cmu', 'wgmma'], required=True)
    ap.add_argument('--cmu-variant', choices=['baseline', 'combined'], default='baseline')
    ap.add_argument('--cores', type=int, choices=[2, 4], required=True)
    ap.add_argument('--clock-mhz', type=int, default=400)
    ap.add_argument('--shapes', nargs='+', type=shape, default=DECODE_SHAPES)
    ap.add_argument('--output', type=Path, required=True)
    args = ap.parse_args()
    if args.cmu_variant != 'baseline' and args.backend != 'cmu':
        ap.error('combined optimizations require the CMU backend')
    if not Path('config.mk').exists():
        ap.error('run in a freshly configured build directory')
    if args.clock_mhz <= 0 or len(args.shapes) != len(set(args.shapes)):
        ap.error('clock must be positive and shapes unique')
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    source = Path(re.search(r'^VORTEX_HOME\s*\?=\s*(.+)$', Path('config.mk').read_text(), re.M)[1])
    base, backends = profile('wgmma-scaling', args.cores)
    _, flags, peak = next(b for b in backends if b[0] == args.backend)
    # Library tracing normally stays disabled; power needs pipeline/FIFO state.
    configs = f'{base} {flags} {VARIANTS[args.cmu_variant]} -DPOWER_TRACE -DTRACING_ALL -DVX_CFG_PLATFORM_CLOCK_RATE={args.clock_mhz}'
    combined = args.cmu_variant == 'combined'
    manifest = dict(schema=1, complete=False, backend=args.backend, cores=args.cores,
                    clock_mhz=args.clock_mhz, configs=configs, cmu_variant=args.cmu_variant, runs=[],
                    revision=subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip(),
                    window='start pulse through busy deassertion; idle is 1024 clocks before start',
                    source_files={})
    (output/'source.diff').write_text(subprocess.check_output(['git', '-C', str(source), 'diff', 'HEAD'], text=True))
    paths = list((source/'hw/rtl').rglob('*.sv')) + list((source/'hw/rtl').rglob('*.vh'))
    paths += list((source/'sim/rtlsim').glob('*')) + list((source/'tests/regression'/f'{args.backend}_fused').glob('*'))
    paths += [source/'ci/cmu_power_activity.py', source/'ci/cmu_fused_compare.py', source/'ci/cmu_optimization_compare.py',
              source/'sw/kernel/include/vx_cmu.h', source/'VERSION', source/'VX_config.toml', source/'VX_types.toml']
    for path in paths:
        if path.is_file():
            manifest['source_files'][str(path.relative_to(source))] = sha256(path)
    rows = []
    (output/'manifest.json').write_text(json.dumps(manifest, indent=2)+'\n')
    cases = [('launch', m, k) for m, k in args.shapes] + [('idle', 1, 64)]
    for mode, m, k in cases:
        name = f'{args.backend}-{mode}-m{m}-k{k}'
        raw = output/(name+'.saif')
        logpath = output/(name+'.log')
        env = dict(os.environ, CONFIGS=configs, OBJCACHE='', SAIF='1', SAIF_FILE=str(raw))
        env.pop('POWER_IDLE', None)
        if mode == 'idle':
            env['POWER_IDLE'] = '1'
        command = ['bash', 'ci/blackbox.sh', '--driver=rtlsim', f'--app={args.backend}_fused',
                   f'--args=-m{m} -k{k}', '--perf=7', '--saif', f'--saif_file={raw}']
        print(f'Running {name}', flush=True)
        with logpath.open('w') as log:
            subprocess.run(command, env=env, stdout=log, stderr=subprocess.STDOUT, check=True)
        text = logpath.read_text()
        result = workload_result(text, args.backend, m, k, args.cores, peak, epilogue=combined)
        stamp = Path('tests/regression')/f'{args.backend}_fused/config.stamp'
        validate_build(stamp.read_text(), configs, args.backend)
        if args.backend == 'cmu':
            for feature, value in {'VX_CFG_CMU_WRITE_WINDOW': 8 if combined else 1,
                                   'VX_CFG_CMU_PREFETCH_ENABLED': int(combined),
                                   'VX_CFG_CMU_EPILOGUE_ENABLED': int(combined),
                                   'VX_CFG_L2_ENABLED': 0, 'VX_CFG_L3_ENABLED': 0}.items():
                found = set(re.findall(r'(?:^|\s)-D' + feature + r'=(\d+)(?=\s|$)', stamp.read_text()))
                if found != {str(value)}:
                    raise ValueError(f'compiled feature mismatch: {feature}: {found} != {value}')
        (output/'config.stamp').write_bytes(stamp.read_bytes())
        window = re.findall(r'^POWER_WINDOW: mode=(\w+) cycles=(\d+) half_periods=(\d+)$', text, re.M)
        if len(window) != 1 or window[0][0] != mode:
            raise ValueError('missing or inconsistent activity window')
        cycles, half_periods = map(int, window[0][1:])
        with raw.open() as stream:
            duration = next(int(match[1]) for line in stream if (match := re.search(r'\(DURATION (\d+)\)', line)))
        if duration != half_periods or duration != cycles * 2:
            raise ValueError(f'SAIF duration {duration} does not match {cycles} clocks')
        banks = memory_counts(text)
        if args.backend == 'cmu' and mode == 'launch':
            check_cmu_counts(banks, m, k, epilogue=combined)
        if mode == 'idle' and any(b['writes'] for b in banks):
            raise ValueError('idle capture has RAM writes')
        (output/(name+'.ram.json')).write_text(json.dumps(banks, indent=2)+'\n')
        with raw.open('rb') as src, gzip.GzipFile(str(raw)+'.gz', 'wb', mtime=0) as dst:
            import shutil
            shutil.copyfileobj(src, dst)
        raw.unlink()
        result.update(mode=mode, activity_cycles=cycles, clock_mhz=args.clock_mhz)
        rows.append(result)
        run = dict(name=name, command=command, result=result, kernel_sha256=sha256(stamp.parent/'kernel.vxbin'))
        run['files'] = {p.name: sha256(p) for p in output.glob(name+'.*')}
        manifest['runs'].append(run)
        (output/'manifest.json').write_text(json.dumps(manifest, indent=2)+'\n')
        with (output/'results.csv').open('w') as stream:
            writer = csv.DictWriter(stream, fieldnames=list(result))
            writer.writeheader(); writer.writerows(rows)
    manifest['complete'] = True
    manifest['config_sha256'] = sha256(output/'config.stamp')
    manifest['source_diff_sha256'] = sha256(output/'source.diff')
    (output/'manifest.json').write_text(json.dumps(manifest, indent=2)+'\n')


if __name__ == '__main__':
    main()

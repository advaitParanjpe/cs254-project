#!/usr/bin/env python3
"""Run matched fused MLP workloads from a configured build directory."""
import argparse
import csv
import datetime
import json
import os
from pathlib import Path
import re
import subprocess


def parse_result(log):
    if not re.search(r'^PASSED: \d+ output elements, 0 errors$', log, re.M):
        raise ValueError('workload did not pass its CPU reference')
    patterns = {
        'execution': r'^PERF: instrs=(\d+), cycles=(\d+),',
        'memory': r'^PERF: memory: reqs=(\d+) \(r=(\d+), w=(\d+)\)',
        'intermediate': r'^Materialized intermediate rows: (\d+), payload: (\d+) bytes$',
    }
    matches = {}
    for name, pattern in patterns.items():
        found = re.findall(pattern, log, re.M)
        if not found or len(set(found)) != 1:
            raise ValueError(f'missing or inconsistent {name} counters')
        matches[name] = tuple(map(int, found[-1]))
    instrs, cycles = matches['execution']
    requests, reads, writes = matches['memory']
    rows, payload = matches['intermediate']
    if cycles <= 0 or requests != reads + writes:
        raise ValueError('invalid performance counters')
    return dict(instructions=instrs, cycles=cycles, memory_reads=reads,
                memory_writes=writes, materialized_rows=rows,
                materialized_intermediate_bytes=payload)


def shape(text):
    try:
        m, k = map(int, text.lower().split('x'))
        if 1 <= m <= 128 and 64 <= k <= 4096 and k % 64 == 0:
            return m, k
    except ValueError:
        pass
    raise argparse.ArgumentTypeError('shape must be MxK: M=1..128, K=64..4096 in multiples of 64')



def profile(name):
    common = ('-DVX_CFG_NUM_CLUSTERS=1 -DVX_CFG_NUM_THREADS=8 '
              '-DVX_CFG_ISSUE_WIDTH=1 -DVX_CFG_DISPATCH_QUEUE_SIZE=8 '
              '-DVX_CFG_DCACHE_WRITEBACK=1')
    if name == 'wmma-single':
        base = common + ' -DVX_CFG_NUM_CORES=1 -DVX_CFG_SOCKET_SIZE=1 -DVX_CFG_NUM_WARPS=4'
        return base, [('cmu', '-DVX_CFG_EXT_CMU_ENABLE', 256),
                      ('tcu', '-DVX_CFG_EXT_TCU_ENABLE', 32)]
    if name == 'wgmma-equal-mac':
        base = common + (' -DVX_CFG_NUM_CORES=4 -DVX_CFG_SOCKET_SIZE=4'
                         ' -DVX_CFG_NUM_DCACHES=4 -DVX_CFG_NUM_WARPS=8'
                         ' -DVX_CFG_LMEM_LOG_SIZE=15 -DVX_CFG_NUM_DXA_CORES=1')
        tuned = ('-DVX_CFG_EXT_TCU_ENABLE -DVX_CFG_EXT_DXA_ENABLE'
                 ' -DVX_CFG_TCU_WGMMA_ENABLE -DVX_CFG_TCU_FEDP2K'
                 ' -DVX_CFG_TCU_BPREFETCH_ENABLE -DVX_CFG_TCU_BPREFETCH_DEPTH=2')
        return base, [('cmu', '-DVX_CFG_EXT_CMU_ENABLE', 256), ('wgmma', tuned, 256)]
    raise ValueError(f'unknown profile: {name}')

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--profile', choices=['wmma-single', 'wgmma-equal-mac'], default='wmma-single')
    parser.add_argument('--driver', choices=['simx', 'rtlsim', 'xrt'], default='simx')
    parser.add_argument('--shapes', nargs='+', type=shape, default=[(1, 64), (17, 192), (128, 256)])
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if len(set(args.shapes)) != len(args.shapes):
        parser.error('shapes must be unique')
    if not Path('config.mk').is_file() or not Path('ci/blackbox.sh').is_file():
        parser.error('run from a configured build directory after ../configure')
    args.output.mkdir(parents=True, exist_ok=False)
    source = Path(__file__).resolve().parent.parent
    # Generated scripts may be copies; config.mk records the actual source tree.
    source_match = re.search(r'^VORTEX_HOME\s*\?=\s*(.+)$', Path('config.mk').read_text(), re.M)
    if source_match:
        source = Path(source_match[1])
    base, backends = profile(args.profile)
    manifest = dict(profile=args.profile, backends=backends, driver=args.driver, shapes=args.shapes, configs=base,
                    timestamp=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                    revision=subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip(),
                    status=subprocess.check_output(['git', '-C', str(source), 'status', '--short'], text=True),
                    config=Path('config.mk').read_text(), commands=[],
                    window='whole device launch including dispatch, both GEMMs, activation and synchronization',
                    comparison=('equal installed FP16 MAC capacity; not equal area or active utilization'
                                if args.profile == 'wgmma-equal-mac' else
                                'workload matched; not equal MAC capacity or tuned TCU baseline'),
                    input_policy='deterministic dyadic FP16; no warmup; WGMMA input packing on host excluded',
                    intermediate_policy='WGMMA retains P in local memory and writes a global validation copy; CMU reloads via DXA')
    (args.output / 'source.diff').write_text(subprocess.check_output(
        ['git', '-C', str(source), 'diff', 'HEAD'], text=True))
    # git diff omits new workload files; preserve their exact contents too.
    snapshot = args.output / 'sources'
    for directory in ('cmu_fused', 'tcu_fused', 'wgmma_fused'):
        for path in (source / 'tests/regression' / directory).iterdir():
            if path.is_file():
                dst = snapshot / directory / path.name
                dst.parent.mkdir(parents=True, exist_ok=True)
                dst.write_bytes(path.read_bytes())
    for relative in ('ci/cmu_fused_compare.py', 'VX_config.toml', 'VX_types.toml', 'VERSION'):
        dst = snapshot / relative
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes((source / relative).read_bytes())
    rows = []
    for backend, flags, peak_macs in backends:
        env = dict(os.environ, OBJCACHE='', CONFIGS=base + ' ' + flags)
        for m, k in args.shapes:
            command = ['bash', 'ci/blackbox.sh', f'--driver={args.driver}',
                       f'--app={backend}_fused', f'--args=-m{m} -k{k}', '--perf=7']
            manifest['commands'].append(dict(argv=command, configs=env['CONFIGS']))
            (args.output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
            log_path = args.output / f'{backend}-m{m}-k{k}.log'
            print(f'Running {backend} M={m} K={k}: {log_path}', flush=True)
            with log_path.open('w') as log:
                subprocess.run(command, env=env, stdout=log, stderr=subprocess.STDOUT, check=True)
            counters = parse_result(log_path.read_text())
            useful_macs = m * 64 * (k + 64)
            executed_rows = counters['materialized_rows']
            result = dict(backend=backend, m=m, k=k, logical_flops=2*useful_macs,
                          peak_macs_per_cycle=peak_macs, useful_macs=useful_macs,
                          executed_macs=executed_rows*64*(k+64),
                          useful_mac_utilization=useful_macs/(counters['cycles']*peak_macs),
                          logical_intermediate_bytes=12*m*64, **counters)
            rows.append(result)
            with (args.output / 'results.csv').open('w') as out:
                writer = csv.DictWriter(out, fieldnames=list(result))
                writer.writeheader()
                writer.writerows(rows)
    print(f'Results: {args.output / "results.csv"}', flush=True)


if __name__ == '__main__':
    main()

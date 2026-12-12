#!/usr/bin/env python3
"""Run matched fused MLP workloads from a configured build directory."""
import argparse
import csv
import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess


DECODE_SHAPES = [(1, 64), (1, 256), (1, 1024), (1, 4096), (4, 256),
                 (16, 256), (33, 192), (64, 256), (128, 256), (128, 4096)]


def parse_result(log):
    passes = re.findall(r'^PASSED: (\d+) output elements, 0 errors$', log, re.M)
    if not passes or len(set(passes)) != 1 or re.search(r'^(?:FAIL|FAILED|Device status):', log, re.M):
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
    if min(instrs, cycles, rows, payload, int(passes[0])) <= 0 or requests != reads + writes:
        raise ValueError('invalid performance counters')
    return dict(instructions=instrs, cycles=cycles, memory_reads=reads,
                memory_writes=writes, materialized_rows=rows,
                materialized_intermediate_bytes=payload)


def workload_result(log, backend, m, k, cores, peak_macs, epilogue=False):
    banners = re.findall(r'^(CMU|TCU|WGMMA) fused MLP: M=(\d+) K=(\d+) hidden=64 N=64, ReLU and FP16 intermediate$', log, re.M)
    if set(banners) != {(backend.upper(), str(m), str(k))}:
        raise ValueError('workload identity does not match requested backend/shape')
    if set(re.findall(r'^PASSED: (\d+) output elements, 0 errors$', log, re.M)) != {str(m * 64)}:
        raise ValueError('incorrect validated output count')
    counters = parse_result(log)
    tile_rows = {'cmu': 1, 'tcu': 8, 'wgmma': 32}[backend]
    rows = (m + tile_rows - 1) // tile_rows * tile_rows
    if epilogue and backend != 'cmu':
        raise ValueError('local epilogue requires CMU')
    payload = rows * 64 * (6 if epilogue else 10 if backend == 'wgmma' else 12)
    if (counters['materialized_rows'], counters['materialized_intermediate_bytes']) != (rows, payload):
        raise ValueError('unexpected row padding or intermediate payload')
    useful_macs = m * 64 * (k + 64)
    ctas = rows // 32 if backend == 'wgmma' else 1
    return dict(backend=backend, cores=cores, m=m, k=k, ctas=ctas,
                max_participating_cores=min(cores, ctas), logical_flops=2*useful_macs,
                peak_macs_per_cycle=peak_macs, useful_macs=useful_macs,
                executed_macs=rows*64*(k+64),
                useful_mac_utilization=useful_macs/(counters['cycles']*peak_macs),
                logical_intermediate_bytes=(6 if epilogue else 12)*m*64, **counters)


def validate_build(stamp, configs, backend):
    def defines(text):
        result = {}
        for name, value in re.findall(r'(?:^|\s)-D(\w+)(?:=([^\s]+))?', text):
            result.setdefault(name, set()).add(value or '1')
        return result

    actual = defines(stamp)
    expected = defines(configs + ' -DPERF_ENABLE')
    expected.update({name: {str(value)} for name, value in {
        'VX_CFG_XLEN': 32, 'VX_CFG_CMU_DIM': 16,
        'VX_CFG_EXT_CMU_ENABLED': int(backend == 'cmu'),
        'VX_CFG_EXT_TCU_ENABLED': int(backend != 'cmu'),
        **({'VX_CFG_NUM_TCU_BLOCKS': 1, 'VX_CFG_NUM_TCU_LANES': 8} if backend != 'cmu' else {}),
    }.items()})
    for name, values in expected.items():
        if actual.get(name) != values:
            raise ValueError(f'compiled configuration mismatch: {name}: {actual.get(name)} != {values}')


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def shape(text):
    try:
        m, k = map(int, text.lower().split('x'))
        if 1 <= m <= 128 and 64 <= k <= 4096 and k % 64 == 0:
            return m, k
    except ValueError:
        pass
    raise argparse.ArgumentTypeError('shape must be MxK: M=1..128, K=64..4096 in multiples of 64')



def profile(name, cores=None):
    cores = (1 if name == 'wmma-single' else 4) if cores is None else cores
    common = ('-DVX_CFG_NUM_CLUSTERS=1 -DVX_CFG_NUM_THREADS=8 '
              '-DVX_CFG_ISSUE_WIDTH=1 -DVX_CFG_DISPATCH_QUEUE_SIZE=8 '
              '-DVX_CFG_DCACHE_WRITEBACK=1')
    if name == 'wmma-single':
        if cores != 1:
            raise ValueError('wmma-single requires one core')
        base = common + ' -DVX_CFG_NUM_CORES=1 -DVX_CFG_SOCKET_SIZE=1 -DVX_CFG_NUM_WARPS=4'
        return base, [('cmu', '-DVX_CFG_EXT_CMU_ENABLE', 256),
                      ('tcu', '-DVX_CFG_EXT_TCU_ENABLE', 32)]
    if name in ('wgmma-equal-mac', 'wgmma-scaling'):
        if cores not in (2, 4) or (name == 'wgmma-equal-mac' and cores != 4):
            raise ValueError('equal-MAC requires four cores; scaling supports two or four')
        base = common + (f' -DVX_CFG_NUM_CORES={cores} -DVX_CFG_SOCKET_SIZE={cores}'
                         f' -DVX_CFG_NUM_DCACHES={cores} -DVX_CFG_NUM_WARPS=8'
                         ' -DVX_CFG_LMEM_LOG_SIZE=15 -DVX_CFG_NUM_DXA_CORES=1')
        tuned = ('-DVX_CFG_EXT_TCU_ENABLE -DVX_CFG_EXT_DXA_ENABLE'
                 ' -DVX_CFG_TCU_WGMMA_ENABLE -DVX_CFG_TCU_FEDP2K'
                 ' -DVX_CFG_TCU_BPREFETCH_ENABLE -DVX_CFG_TCU_BPREFETCH_DEPTH=2')
        return base, [('cmu', '-DVX_CFG_EXT_CMU_ENABLE', 256), ('wgmma', tuned, cores * 64)]
    raise ValueError(f'unknown profile: {name}')

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--profile', choices=['wmma-single', 'wgmma-equal-mac', 'wgmma-scaling'], default='wmma-single')
    parser.add_argument('--cores', type=int, choices=[1, 2, 4])
    parser.add_argument('--driver', choices=['simx', 'rtlsim', 'xrt'], default='simx')
    shapes = parser.add_mutually_exclusive_group()
    shapes.add_argument('--shapes', nargs='+', type=shape)
    shapes.add_argument('--decode-shapes', action='store_true', help='ten decode and occupancy-control shapes')
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    args.cores = args.cores if args.cores is not None else (1 if args.profile == 'wmma-single' else 4)
    args.shapes = DECODE_SHAPES if args.decode_shapes else (args.shapes or [(1, 64), (17, 192), (128, 256)])
    try:
        base, backends = profile(args.profile, args.cores)
    except ValueError as error:
        parser.error(str(error))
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
    manifest = dict(schema=2, complete=False, profile=args.profile, cores=args.cores,
                    backends=backends, driver=args.driver, shapes=args.shapes, configs=base,
                    timestamp=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                    revision=subprocess.check_output(['git', '-C', str(source), 'rev-parse', 'HEAD'], text=True).strip(),
                    status=subprocess.check_output(['git', '-C', str(source), 'status', '--short'], text=True),
                    config=Path('config.mk').read_text(), commands=[],
                    window='whole device launch including dispatch, both GEMMs, activation and synchronization',
                    comparison=('fixed 64 FP16 MACs/core WGMMA versus fixed 256-MAC CMU; equal installed MACs only at four cores'
                                if args.profile != 'wmma-single' else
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
    for relative in ('ci/cmu_fused_compare.py', 'sim/simx/issue_arbiter.h',
                     'VX_config.toml', 'VX_types.toml', 'VERSION'):
        dst = snapshot / relative
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes((source / relative).read_bytes())
    manifest['source_hashes'] = {str(path.relative_to(snapshot)): sha256(path)
                                 for path in sorted(snapshot.rglob('*')) if path.is_file()}
    manifest['source_diff_sha256'] = sha256(args.output / 'source.diff')
    rows = []
    for backend, flags, peak_macs in backends:
        env = dict(os.environ, OBJCACHE='', CONFIGS=base + ' ' + flags)
        for m, k in args.shapes:
            command = ['bash', 'ci/blackbox.sh', f'--driver={args.driver}',
                       f'--app={backend}_fused', f'--args=-m{m} -k{k}', '--perf=7']
            run = dict(backend=backend, m=m, k=k, argv=command, configs=env['CONFIGS'])
            manifest['commands'].append(run)
            (args.output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
            log_path = args.output / f'{backend}-m{m}-k{k}.log'
            print(f'Running {backend} M={m} K={k}: {log_path}', flush=True)
            with log_path.open('w') as log:
                subprocess.run(command, env=env, stdout=log, stderr=subprocess.STDOUT, check=True)
            app = Path('tests/regression') / f'{backend}_fused'
            stamp = (app / 'config.stamp').read_text()
            validate_build(stamp, env['CONFIGS'], backend)
            stamp_path = args.output / f'{backend}-config.stamp'
            stamp_path.write_text(stamp)
            result = workload_result(log_path.read_text(), backend, m, k, args.cores, peak_macs)
            run.update(log=log_path.name, log_sha256=sha256(log_path),
                       build_config=stamp_path.name, build_config_sha256=sha256(stamp_path),
                       kernel_sha256=sha256(app / 'kernel.vxbin'))
            (args.output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
            rows.append(result)
            with (args.output / 'results.csv').open('w') as out:
                writer = csv.DictWriter(out, fieldnames=list(result))
                writer.writeheader()
                writer.writerows(rows)
    manifest['complete'] = True
    (args.output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print(f'Results: {args.output / "results.csv"}', flush=True)


if __name__ == '__main__':
    main()

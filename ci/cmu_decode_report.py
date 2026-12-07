#!/usr/bin/env python3
"""Verify and summarize two/four-core fused decode sweeps; optionally plot them."""
import argparse
import csv
import json
from pathlib import Path

from cmu_fused_compare import profile, sha256, validate_build, workload_result


def load_run(directory):
    manifest = json.loads((directory / 'manifest.json').read_text())
    cores = manifest['cores']
    if manifest.get('schema') != 2 or not manifest.get('complete'):
        raise ValueError('incomplete or unsupported result manifest')
    if manifest['profile'] != 'wgmma-scaling' or cores not in (2, 4):
        raise ValueError('report requires two/four-core wgmma-scaling runs')
    base, backends = profile('wgmma-scaling', cores)
    if manifest['configs'] != base or manifest['backends'] != [list(b) for b in backends]:
        raise ValueError('unexpected hardware configuration')
    if sha256(directory / 'source.diff') != manifest['source_diff_sha256']:
        raise ValueError('source diff checksum mismatch')
    for relative, digest in manifest['source_hashes'].items():
        if sha256(directory / 'sources' / relative) != digest:
            raise ValueError(f'source checksum mismatch: {relative}')
    shapes = [tuple(s) for s in manifest['shapes']]
    if len(shapes) != len(set(shapes)) or not shapes:
        raise ValueError('missing or duplicate shapes')
    expected = {(backend, m, k) for backend, _, _ in backends for m, k in shapes}
    results = {}
    for run in manifest['commands']:
        key = run['backend'], run['m'], run['k']
        if key not in expected or key in results:
            raise ValueError('unexpected or duplicate workload')
        backend, m, k = key
        _, flags, peak = next(b for b in backends if b[0] == backend)
        argv = ['bash', 'ci/blackbox.sh', f'--driver={manifest["driver"]}',
                f'--app={backend}_fused', f'--args=-m{m} -k{k}', '--perf=7']
        if run['configs'] != base + ' ' + flags or run['argv'] != argv:
            raise ValueError('run command does not match experiment')
        for field in ('log', 'build_config'):
            if sha256(directory / run[field]) != run[field + '_sha256']:
                raise ValueError(f'{field} checksum mismatch')
        validate_build((directory / run['build_config']).read_text(), run['configs'], backend)
        results[key] = workload_result((directory / run['log']).read_text(), backend, m, k, cores, peak)
    if set(results) != expected:
        raise ValueError('missing workload results')
    with (directory / 'results.csv').open(newline='') as stream:
        saved = list(csv.DictReader(stream))
    if len(saved) != len(results):
        raise ValueError('CSV/manifest row count mismatch')
    seen = set()
    for row in saved:
        key = row['backend'], int(row['m']), int(row['k'])
        if key not in results or key in seen or row.keys() != results[key].keys():
            raise ValueError('unexpected or duplicate CSV row')
        seen.add(key)
        for field, value in results[key].items():
            if type(value)(row[field]) != value:
                raise ValueError(f'CSV/raw-log disagreement: {key} {field}')
    return manifest, list(results.values())


def summarize(directories):
    runs = [load_run(Path(directory)) for directory in directories]
    if len(runs) != 2 or {m['cores'] for m, _ in runs} != {2, 4}:
        raise ValueError('provide exactly one two-core and one four-core sweep')
    for field in ('driver', 'revision', 'source_hashes', 'source_diff_sha256', 'shapes',
                  'window', 'input_policy', 'intermediate_policy'):
        if runs[0][0][field] != runs[1][0][field]:
            raise ValueError(f'experiments differ in {field}')
    rows = sorted((r for _, values in runs for r in values),
                  key=lambda r: (r['cores'], r['m'], r['k'], r['backend']))
    index = {(r['cores'], r['m'], r['k'], r['backend']): r for r in rows}
    pairs, scaling = [], []
    for m, k in runs[0][0]['shapes']:
        for cores in (2, 4):
            cmu, wg = (index[cores, m, k, backend] for backend in ('cmu', 'wgmma'))
            pairs.append(dict(cores=cores, m=m, k=k,
                              equal_installed_macs=cmu['peak_macs_per_cycle'] == wg['peak_macs_per_cycle'],
                              cmu_cycles=cmu['cycles'], wgmma_cycles=wg['cycles'],
                              cmu_speedup=wg['cycles']/cmu['cycles'],
                              wgmma_ctas=wg['ctas'],
                              wgmma_max_participating_cores=wg['max_participating_cores']))
        for backend in ('cmu', 'wgmma'):
            two, four = (index[cores, m, k, backend] for cores in (2, 4))
            scaling.append(dict(backend=backend, m=m, k=k, cycles_2core=two['cycles'],
                                cycles_4core=four['cycles'], speedup_2_to_4=two['cycles']/four['cycles'],
                                peak_macs_2core=two['peak_macs_per_cycle'],
                                peak_macs_4core=four['peak_macs_per_cycle']))
    return rows, pairs, scaling


def write_csv(path, rows):
    with path.open('w', newline='') as stream:
        writer = csv.DictWriter(stream, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)


def plot_results(output, pairs, scaling):
    import matplotlib
    matplotlib.use('Agg')
    import matplotlib.pyplot as plt

    equal = [p for p in pairs if p['cores'] == 4]
    labels = [f'{p["m"]} / {p["k"]}' for p in equal]
    fig, axes = plt.subplots(2, 1, figsize=(11, 7), constrained_layout=True)
    axes[0].bar(labels, [p['cmu_speedup'] for p in equal], color='#2166ac')
    axes[0].axhline(1, color='#555555', linestyle='--', linewidth=1)
    axes[0].set_ylabel('WGMMA cycles / CMU cycles')
    axes[0].set_title('Four cores: equal installed 256 FP16 MACs/cycle; higher favors CMU')
    for backend, color in [('cmu', '#2166ac'), ('wgmma', '#b35806')]:
        points = [s for s in scaling if s['backend'] == backend]
        axes[1].plot(labels, [s['speedup_2_to_4'] for s in points],
                     marker='o', color=color, label=backend.upper())
    axes[1].axhline(1, color='#555555', linestyle='--', linewidth=1)
    axes[1].set_ylim(bottom=0)
    axes[1].set_ylabel('2-core cycles / 4-core cycles')
    axes[1].set_xlabel('M / K (hidden width = output width = 64)')
    axes[1].set_title('Fixed-work scaling: CMU remains 256 MACs/cycle; WGMMA grows 128 to 256')
    axes[1].legend()
    fig.savefig(output / 'decode-scaling.svg')
    fig.savefig(output / 'decode-scaling.png', dpi=180)
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('runs', nargs=2, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--plot', action='store_true', help='requires matplotlib')
    args = parser.parse_args()
    rows, pairs, scaling = summarize(args.runs)
    args.output.mkdir(parents=True, exist_ok=False)
    for name, values in [('results', rows), ('comparisons', pairs), ('scaling', scaling)]:
        write_csv(args.output / f'{name}.csv', values)
    if args.plot:
        plot_results(args.output, pairs, scaling)
    print(f'Verified {len(rows)} runs, {len(pairs)} paired comparisons, {len(scaling)} scaling comparisons')


if __name__ == '__main__':
    main()

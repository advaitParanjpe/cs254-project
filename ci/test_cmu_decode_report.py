import csv
import json

import pytest

from cmu_decode_report import load_run, summarize, write_csv
from cmu_fused_compare import profile, sha256, workload_result


@pytest.fixture
def runs(tmp_path):
    directories = []
    for cores in (2, 4):
        directory = tmp_path / str(cores)
        directory.mkdir()
        (directory / 'source.diff').write_text('')
        (directory / 'sources').mkdir()
        (directory / 'sources/input').write_text('same source')
        base, backends = profile('wgmma-scaling', cores)
        manifest = dict(schema=2, complete=True, profile='wgmma-scaling', cores=cores,
                        configs=base, backends=backends, driver='simx', revision='test',
                        source_hashes={'input': sha256(directory / 'sources/input')},
                        source_diff_sha256=sha256(directory / 'source.diff'),
                        shapes=[[128, 256]], commands=[], window='same window',
                        input_policy='same inputs', intermediate_policy='same intermediates')
        rows = []
        for backend, flags, peak in backends:
            cycles = 1000 if backend == 'cmu' else (2000 if cores == 2 else 1250)
            payload = 128 * 64 * (12 if backend == 'cmu' else 10)
            log = (f'{backend.upper()} fused MLP: M=128 K=256 hidden=64 N=64, ReLU and FP16 intermediate\n'
                   f'Materialized intermediate rows: 128, payload: {payload} bytes\n'
                   'PERF: memory: reqs=10 (r=7, w=3), lat=1.0 cyc\n'
                   f'PERF: instrs=20, cycles={cycles}, IPC=0.020\n'
                   'PASSED: 8192 output elements, 0 errors\n')
            log_path, stamp_path = directory / f'{backend}.log', directory / f'{backend}.stamp'
            log_path.write_text(log)
            configs = base + ' ' + flags
            stamp_path.write_text(configs + ' -DPERF_ENABLE -DVX_CFG_XLEN=32 -DVX_CFG_CMU_DIM=16'
                                  f' -DVX_CFG_EXT_CMU_ENABLED={int(backend == "cmu")}'
                                  f' -DVX_CFG_EXT_TCU_ENABLED={int(backend == "wgmma")}'
                                  ' -DVX_CFG_NUM_TCU_BLOCKS=1 -DVX_CFG_NUM_TCU_LANES=8')
            manifest['commands'].append(dict(backend=backend, m=128, k=256, configs=configs,
                argv=['bash', 'ci/blackbox.sh', '--driver=simx', f'--app={backend}_fused',
                      '--args=-m128 -k256', '--perf=7'],
                log=log_path.name, log_sha256=sha256(log_path),
                build_config=stamp_path.name, build_config_sha256=sha256(stamp_path)))
            rows.append(workload_result(log, backend, 128, 256, cores, peak))
        (directory / 'manifest.json').write_text(json.dumps(manifest))
        write_csv(directory / 'results.csv', rows)
        directories.append(directory)
    return directories


def test_summary(runs):
    rows, pairs, scaling = summarize(runs)
    assert len(rows) == 4
    assert [p['equal_installed_macs'] for p in pairs] == [False, True]
    assert [p['cmu_speedup'] for p in pairs] == [2, 1.25]
    assert [s['speedup_2_to_4'] for s in scaling] == [1, 1.6]
    assert [p['wgmma_max_participating_cores'] for p in pairs] == [2, 4]


@pytest.mark.parametrize('field,value', [('complete', False), ('driver', 'rtlsim'),
                                      ('revision', 'other'), ('shapes', [[1, 64]])])
def test_reject_mixed_or_incomplete_evidence(runs, field, value):
    path = runs[0] / 'manifest.json'
    manifest = json.loads(path.read_text())
    manifest[field] = value
    path.write_text(json.dumps(manifest))
    with pytest.raises(ValueError):
        summarize(runs)


@pytest.mark.parametrize('file', ['cmu.log', 'cmu.stamp', 'source.diff', 'sources/input'])
def test_reject_modified_evidence(runs, file):
    path = runs[0] / file
    path.write_text(path.read_text() + '\nchanged')
    with pytest.raises(ValueError, match='checksum mismatch'):
        load_run(runs[0])


def test_reject_modified_csv(runs):
    path = runs[0] / 'results.csv'
    with path.open() as stream:
        rows = list(csv.DictReader(stream))
    rows[0]['cycles'] = '999'
    write_csv(path, rows)
    with pytest.raises(ValueError, match='CSV/raw-log disagreement'):
        load_run(runs[0])


def test_reject_duplicate_or_missing_runs(runs):
    with pytest.raises(ValueError):
        summarize([runs[0], runs[0]])
    path = runs[0] / 'manifest.json'
    manifest = json.loads(path.read_text())
    manifest['commands'].pop()
    path.write_text(json.dumps(manifest))
    with pytest.raises(ValueError, match='missing workload'):
        summarize(runs)

import pytest
from cmu_fused_compare import parse_result, shape, profile, workload_result, validate_build


VALID = '''Materialized intermediate rows: 16, payload: 12288 bytes
PERF: memory: reqs=10 (r=7, w=3), lat=1.0 cyc
PERF: instrs=20, cycles=30, IPC=0.667
PASSED: 64 output elements, 0 errors
'''


def test_result():
    result = parse_result(VALID)
    assert result['cycles'] == 30
    assert result['memory_reads'] == 7
    assert result['materialized_intermediate_bytes'] == 12288
    assert parse_result(VALID + VALID) == result


@pytest.mark.parametrize('log', [
    VALID.replace('PASSED:', 'FAILED:'),
    VALID.replace('reqs=10', 'reqs=11'),
    VALID.replace('cycles=30', 'cycles=0'),
    VALID.replace('PERF: memory:', 'unavailable:'),
    VALID + 'PERF: instrs=20, cycles=31, IPC=0.645\n',
])
def test_reject_invalid_result(log):
    with pytest.raises(ValueError):
        parse_result(log)


def test_shapes():
    assert shape('17x192') == (17, 192)
    import argparse
    for value in ['0x64', '129x64', '17x65', '1x8192', 'bad']:
        with pytest.raises(argparse.ArgumentTypeError):
            shape(value)


def test_equal_mac_profile():
    common, backends = profile('wgmma-equal-mac')
    assert '-DVX_CFG_NUM_CORES=4' in common
    assert '-DVX_CFG_SOCKET_SIZE=4' in common
    assert '-DVX_CFG_NUM_WARPS=8' in common
    assert '-DVX_CFG_NUM_DCACHES=4' in common
    assert [b[2] for b in backends] == [256, 256]
    assert '-DVX_CFG_TCU_FEDP2K' in backends[1][1]
    assert '-DVX_CFG_TCU_BPREFETCH_DEPTH=2' in backends[1][1]
    assert '-DVX_CFG_EXT_TCU_ENABLE' not in backends[0][1]
    with pytest.raises(ValueError):
        profile('unknown')


def test_scaling_capacity():
    common, backends = profile('wgmma-scaling', 2)
    assert '-DVX_CFG_NUM_CORES=2' in common
    assert '-DVX_CFG_SOCKET_SIZE=2' in common
    assert '-DVX_CFG_NUM_DCACHES=2' in common
    assert [b[2] for b in backends] == [256, 128]
    assert profile('wgmma-scaling', 4) == profile('wgmma-equal-mac')
    for name, cores in [('wgmma-equal-mac', 2), ('wgmma-scaling', 1), ('wmma-single', 4)]:
        with pytest.raises(ValueError):
            profile(name, cores)


def workload_log(backend='WGMMA', m=33, k=192):
    return (f'{backend} fused MLP: M={m} K={k} hidden=64 N=64, ReLU and FP16 intermediate\n'
            'Materialized intermediate rows: 64, payload: 40960 bytes\n'
            'PERF: memory: reqs=10 (r=7, w=3), lat=1.0 cyc\n'
            'PERF: instrs=20, cycles=30000, IPC=0.001\n'
            'PASSED: 2112 output elements, 0 errors\n')


def test_partial_row_accounting():
    row = workload_result(workload_log(), 'wgmma', 33, 192, 4, 256)
    assert row['ctas'] == row['max_participating_cores'] == 2
    assert row['useful_macs'] == 33 * 64 * 256
    assert row['executed_macs'] == 64 * 64 * 256
    assert row['useful_mac_utilization'] == 33 * 64 / 30000


@pytest.mark.parametrize('old,new', [
    ('WGMMA', 'CMU'), ('M=33', 'M=32'), ('K=192', 'K=64'),
    ('2112 output', '4096 output'), ('rows: 64', 'rows: 33'),
    ('40960 bytes', '49152 bytes'), ('instrs=20', 'instrs=0'),
    ('PASSED:', 'FAILED:'),
])
def test_reject_mismatched_workload(old, new):
    with pytest.raises(ValueError):
        workload_result(workload_log().replace(old, new), 'wgmma', 33, 192, 4, 256)


def test_build_contract():
    configs, backends = profile('wgmma-scaling', 2)
    flags = configs + ' ' + backends[1][1]
    stamp = (flags + ' -DPERF_ENABLE -DVX_CFG_XLEN=32 -DVX_CFG_CMU_DIM=16'
             ' -DVX_CFG_EXT_CMU_ENABLED=0 -DVX_CFG_EXT_TCU_ENABLED=1'
             ' -DVX_CFG_NUM_TCU_BLOCKS=1 -DVX_CFG_NUM_TCU_LANES=8')
    validate_build(stamp, flags, 'wgmma')
    for bad in [stamp.replace('NUM_CORES=2', 'NUM_CORES=4'),
                stamp.replace('NUM_TCU_BLOCKS=1', 'NUM_TCU_BLOCKS=2'),
                stamp.replace(' -DPERF_ENABLE', ''),
                stamp + ' -DVX_CFG_NUM_CORES=4']:
        with pytest.raises(ValueError):
            validate_build(bad, flags, 'wgmma')

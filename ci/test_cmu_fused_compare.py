import pytest
from cmu_fused_compare import parse_result, shape, profile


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

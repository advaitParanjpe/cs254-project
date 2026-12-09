"""Check the device conversion against an independent native FP16 cast."""
import pathlib
import re
import subprocess


def test_activation_rounding(tmp_path):
    config = pathlib.Path('config.mk').read_text()
    source = pathlib.Path(re.search(r'^VORTEX_HOME\s*[?:]?=\s*(.+)$', config, re.M)[1])
    binary = tmp_path / 'activation_test'
    subprocess.run(['g++', '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror',
                    str(source / 'tests/regression/cmu_fused/activation_test.cpp'),
                    '-o', str(binary)], check=True)
    result = subprocess.run([str(binary)], check=True, capture_output=True, text=True)
    assert 'PASSED: 1256000 FP16 conversion checks' in result.stdout

#!/usr/bin/env python3
"""Verify the physical evidence archive and regenerate its energy table without EDA tools."""
import argparse
import csv
import gzip
import hashlib
import json
import math
import os
import re
import subprocess
from pathlib import Path, PurePosixPath
import tarfile
import tempfile

from cmu_fused_compare import sha256
from cmu_power_report import summarize
from cmu_power_analyze import parse_power
from cmu_power_prepare import graph_signature


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('directory', type=Path)
    ap.add_argument('--sta', type=Path, help='also replay one launch per backend with the recorded OpenSTA build')
    args = ap.parse_args()
    metadata = json.loads((args.directory/'evidence.json').read_text())
    archive = args.directory/metadata['archive']
    if sha256(archive) != metadata['sha256']:
        raise ValueError('archive checksum mismatch')
    with tarfile.open(archive, 'r:gz') as tar, tempfile.TemporaryDirectory(prefix='physical-audit-') as temporary:
        root = Path(temporary)
        files = json.load(tar.extractfile('checksums.json'))
        members = tar.getmembers()
        if len({m.name for m in members}) != len(members):
            raise ValueError('duplicate archive members')
        if set(m.name for m in members) != set(files) | {'checksums.json'}:
            raise ValueError('unlisted or missing archive files')
        for member in members:
            path = PurePosixPath(member.name)
            if not member.isfile() or path.is_absolute() or '..' in path.parts:
                raise ValueError('unexpected archive member')
            content = tar.extractfile(member).read()
            if member.name != 'checksums.json' and hashlib.sha256(content).hexdigest() != files[member.name]:
                raise ValueError('checksum mismatch: '+member.name)
            # Only compact inputs to the energy aggregation are needed locally.
            if member.name.startswith(('activity/', 'summary/', 'memory/', 'synthesis/')) or member.name in ('power/cmu/results.json','power/wgmma/results.json'):
                dest = root/member.name
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(content)
        for name in ('power_energy.csv','power_energy.json','area_timing.csv','rtl_simx_parity.csv'):
            if sha256(args.directory/name) != sha256(root/'summary'/name):
                raise ValueError('published summary differs from archived evidence: '+name)
        library_bytes = gzip.decompress(tar.extractfile('library/asap7_rvt_tt.lib.gz').read())
        for backend, prepared, top in [('cmu','cmu','VX_cmu_core_top'), ('wgmma','tcu','VX_tcu_physical_top')]:
            result = json.loads((root/'power'/backend/'results.json').read_text())
            netlist = gzip.decompress(tar.extractfile(f'prepared/{prepared}/power.v.gz').read())
            if hashlib.sha256(netlist).hexdigest() != result['netlist_sha256'] or hashlib.sha256(library_bytes).hexdigest() != result['liberty_sha256']:
                raise ValueError('analysis used different netlist/library inputs')
            before = json.loads(gzip.decompress(tar.extractfile(f'synthesis/{prepared}/netlist/{top}_mapped.json.gz').read()))
            after = json.loads(gzip.decompress(tar.extractfile(f'prepared/{prepared}/input.json.gz').read()))
            if graph_signature(before) != graph_signature(after):
                raise ValueError('power preparation changed electrical connectivity')
            del before, after
            for record in result['records']:
                report = tar.extractfile(f'power/{backend}/{record["name"]}/power.rpt').read().decode()
                if parse_power(report) != record['power']:
                    raise ValueError('raw power report differs from analysis summary')
        costs = json.loads((root/'memory/costs.json').read_text())['costs']
        regenerated = []
        for backend in ('cmu', 'wgmma'):
            regenerated.extend(summarize(root/'power'/backend, root/'activity'/backend, costs))
        original = list(csv.DictReader((args.directory/'power_energy.csv').open()))
        if len(original) != len(regenerated) or len(original) != 22:
            raise ValueError('incomplete summary')
        for saved, row in zip(original, regenerated):
            if set(saved) != set(row):
                raise ValueError('summary schema changed')
            for key, value in row.items():
                if isinstance(value, (int, float)):
                    if not math.isclose(float(saved[key]), value, rel_tol=1e-12, abs_tol=1e-9):
                        raise ValueError('summary differs: '+key)
                elif saved[key] != value:
                    raise ValueError('summary differs: '+key)
        for backend, target in [('cmu','cmu_core'), ('tcu','tcu_physical')]:
            directory = root/'synthesis'/backend
            manifest = json.loads((directory/'manifest.json').read_text())
            if not manifest['complete'] or manifest['clock_mhz'] != 400 or manifest['targets'][target]['slack_ns'] < 0:
                raise ValueError('invalid timing evidence')
            constraints = (directory/target/'clock.sdc').read_text()
            for name, expected in [('target_period', 2.5), ('target_uncertainty', .05), ('target_io_delay', .125)]:
                match = re.search(r'^set '+name+r' ([\d.]+)$', constraints, re.M)
                if not match or float(match[1]) != expected:
                    raise ValueError('unexpected 400 MHz constraint: '+name)
            if (directory/target/'check_setup.rpt').read_text().strip():
                raise ValueError('setup coverage warnings need review')
        if args.sta:
            library = root/'library.lib'
            library.write_bytes(gzip.decompress(tar.extractfile('library/asap7_rvt_tt.lib.gz').read()))
            script = root/'batch.tcl'
            script.write_bytes(tar.extractfile('source/ci/cmu_power_batch.tcl').read())
            for backend, prepared, top, target in [('cmu','cmu','VX_cmu_core_top','cmu_core'), ('wgmma','tcu','VX_tcu_physical_top','tcu_physical')]:
                result = json.loads((root/'power'/backend/'results.json').read_text())
                record = next(r for r in result['records'] if r['name'] == backend+'-launch-m1-k64-unit0')
                output = root/'replay'/backend
                output.mkdir(parents=True)
                netlist = output/'power.v'
                netlist.write_bytes(gzip.decompress(tar.extractfile(f'prepared/{prepared}/power.v.gz').read()))
                activity = output/'activity.saif'
                activity.write_bytes(gzip.decompress(tar.extractfile(f'power/{backend}/{record["name"]}/activity.saif.gz').read()))
                jobs = output/'jobs.tsv'
                jobs.write_text(f'{activity}\t{output}\n')
                env = dict(os.environ, LIB_TGT=str(library), NETLIST=str(netlist), TOP=top,
                           SDC_FILE=str(root/'synthesis'/prepared/target/'clock.sdc'),
                           RPT_DIR=str(output), JOBS_FILE=str(jobs))
                with (output/'sta.log').open('w') as log:
                    subprocess.run([str(args.sta.resolve()), str(script)], env=env, stdout=log, stderr=subprocess.STDOUT, check=True)
                power = parse_power((output/'power.rpt').read_text())
                if any(not math.isclose(power[key], value, rel_tol=1e-6) for key,value in record['power'].items()):
                    raise ValueError('replayed power differs: '+backend)
                slack = float(re.search(r'worst slack max ([-\d.]+)', (output/'worst_slack.rpt').read_text())[1])
                if slack < 0:
                    raise ValueError('replayed timing fails')
                print(f'PASS: {backend} archived launch power replayed ({power["total_mw"]:.6f} mW, slack {slack:+.4f} ns).', flush=True)
    print(f'PASS: {len(files)} archived files verified; all 22 energy rows regenerated; both components pass 400 MHz setup.')


if __name__ == '__main__':
    main()

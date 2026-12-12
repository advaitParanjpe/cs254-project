#!/usr/bin/env python3
"""Estimate matched component power from captured RTL activity at 400 MHz."""
import argparse
from concurrent.futures import ProcessPoolExecutor, ThreadPoolExecutor
import gzip
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import time

from cmu_fused_compare import sha256
from cmu_power_saif import extract


def parse_power(text):
    if 'did not converge' in text or 'Error:' in text or '(Watts)' not in text:
        raise ValueError('power report failed convergence, contains errors, or has unknown units')
    match = re.search(r'^Total\s+([\d.eE+-]+)\s+([\d.eE+-]+)\s+([\d.eE+-]+)\s+([\d.eE+-]+)', text, re.M)
    if not match:
        raise ValueError('power total missing')
    values = list(map(float, match.groups()))
    if any(not math.isfinite(v) or v < 0 for v in values) or not math.isclose(sum(values[:3]), values[3], rel_tol=1e-5):
        raise ValueError('inconsistent power total')
    return dict(zip(('internal_mw', 'switching_mw', 'leakage_mw', 'total_mw'), (v*1000 for v in values)))


def extract_job(job):
    source, prepared, scope, top, prefix, mhz, dest = job
    dest.mkdir(parents=True)
    info = extract(source, prepared/'power.v', scope, top, prefix, mhz, dest/'activity.saif',
                   prepared/'power.json', prepared/'registers.json')
    (dest/'mapping.json').write_text(json.dumps(info, indent=2)+'\n')
    return info


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--activity', type=Path, required=True)
    ap.add_argument('--prepared', type=Path, required=True)
    ap.add_argument('--sdc', type=Path, required=True)
    ap.add_argument('--liberty', type=Path, required=True)
    ap.add_argument('--sta', type=Path, required=True)
    ap.add_argument('--output', type=Path, required=True)
    ap.add_argument('--workers', type=int, default=2)
    ap.add_argument('--sta-workers', type=int, default=2)
    ap.add_argument('--follow', action='store_true', help='map finished captures while the sweep is still running')
    ap.add_argument('--allow-timing-failure', action='store_true',
                    help='retain diagnostic 400 MHz power with explicit failed setup status')
    args = ap.parse_args()
    activity, prepared, output = args.activity.resolve(), args.prepared.resolve(), args.output.resolve()
    def read_manifest():
        deadline = time.monotonic() + (7200 if args.follow else 0)
        while True:
            try:
                return json.loads((activity/'manifest.json').read_text())
            except (FileNotFoundError, json.JSONDecodeError):
                if time.monotonic() >= deadline:
                    raise
                time.sleep(1)
    manifest = read_manifest()
    if (not manifest['complete'] and not args.follow) or manifest['clock_mhz'] != 400 or '-DTRACING_ALL' not in manifest['configs']:
        raise ValueError('complete 400 MHz capture with full library tracing is required')
    backend = manifest['backend']; cores = manifest['cores']
    top, prefix = ('VX_cmu_core_top','cmu') if backend == 'cmu' else ('VX_tcu_physical_top','tcu_unit')
    units = 1 if backend == 'cmu' else cores
    output.mkdir(parents=True, exist_ok=False)
    records = []
    counts = json.loads((prepared/'registers.json').read_text())['counts']
    expected_registers = counts[top]['mapped'] + (256*counts['VX_cmu_pe']['mapped'] if backend == 'cmu' else 0)
    seen=set()
    started=time.monotonic()
    with ProcessPoolExecutor(max_workers=args.workers) as pool:
        pending=[]
        while True:
            manifest=read_manifest()
            for run in manifest['runs']:
                if run['name'] in seen:
                    continue
                seen.add(run['name'])
                for name,digest in run['files'].items():
                    if sha256(activity/name) != digest:
                        raise ValueError(f'capture checksum mismatch: {name}')
                for unit in range(units):
                    name=f'{run["name"]}-unit{unit}'
                    scope='cmu/cmu' if backend == 'cmu' else f'g_cores[{unit}]/core/execute/tcu_unit'
                    job=(activity/(run['name']+'.saif.gz'),prepared,scope,top,prefix,400,output/name)
                    record=dict(name=name,unit=unit,run=run['name'],result=run['result'])
                    records.append(record)
                    pending.append((record,pool.submit(extract_job,job)))
            if manifest['complete']:
                break
            for record,future in pending:
                if future.done():
                    future.result()  # Surface a failed mapping promptly.
            if time.monotonic()-started > 7200:
                raise TimeoutError('capture did not finish within two hours')
            time.sleep(5)
        for record, future in pending:
            mapping=future.result()
            if mapping['register_bits'] < expected_registers * .99:
                raise ValueError(f'{record["name"]}: insufficient sequential coverage: {mapping["register_bits"]}/{expected_registers}')
            record['mapping'] = mapping
            print('Mapped',record['name'],flush=True)
    records.sort(key=lambda r:r['result']['mode'] != 'idle')
    jobs_file = output/'jobs.tsv'
    jobs_file.write_text(''.join(f'{output/r["name"]}/activity.saif\t{output/r["name"]}\n' for r in records))
    script = Path(__file__).with_name('cmu_power_batch.tcl')
    def analyze_chunk(index):
        chunk=output/f'chunk{index}'
        chunk.mkdir()
        selected=records[index::args.sta_workers]
        jobfile=chunk/'jobs.tsv'
        jobfile.write_text(''.join(f'{output/r["name"]}/activity.saif\t{output/r["name"]}\n' for r in selected))
        env=dict(os.environ,LIB_TGT=str(args.liberty.resolve()),NETLIST=str(prepared/'power.v'),TOP=top,
                 SDC_FILE=str(args.sdc.resolve()),RPT_DIR=str(chunk),JOBS_FILE=str(jobfile))
        with (chunk/'sta.log').open('w') as log:
            subprocess.run([str(args.sta.resolve()),str(script)],env=env,stdout=log,stderr=subprocess.STDOUT,check=True)
        log=(chunk/'sta.log').read_text()
        if re.search(r'(^|\n)Error',log):
            raise ValueError('OpenSTA reported an error')
        slack=float(re.search(r'worst slack max ([-\d.]+)',(chunk/'worst_slack.rpt').read_text())[1])
        if slack < 0 and not args.allow_timing_failure:
            raise ValueError('power netlist fails 400 MHz setup timing')
        return slack
    if not 1 <= args.sta_workers <= len(records) or args.workers < 1:
        raise ValueError('invalid worker counts')
    with ThreadPoolExecutor(max_workers=args.sta_workers) as pool:
        slacks = list(pool.map(analyze_chunk,range(args.sta_workers)))
    if len(set(slacks)) != 1:
        raise ValueError('power analysis timing differs between chunks')
    for record in records:
        dest=output/record['name']
        record['power']=parse_power((dest/'power.rpt').read_text())
        annotation=(dest/'annotation.rpt').read_text()
        record['annotated_pins']=int(re.search(r'saif\s+(\d+)',annotation)[1])
        if record['annotated_pins'] < record['mapping']['register_bits']:
            raise ValueError('SAIF reader did not annotate the mapped state')
        raw=dest/'activity.saif'
        with raw.open('rb') as src, gzip.GzipFile(str(raw)+'.gz','wb',mtime=0) as dst:
            shutil.copyfileobj(src,dst)
        raw.unlink()
    result=dict(complete=True,backend=backend,cores=cores,clock_mhz=400,records=records,
                setup_slack_ns=slacks[0],timing_validated=slacks[0] >= 0,
                timing_interpretation=('pre-layout component setup passes; SRAM timing excluded' if slacks[0] >= 0
                                       else 'diagnostic 400 MHz normalization only; setup fails, not achievable-frequency evidence'),
                sta_version=subprocess.check_output([str(args.sta.resolve()),'-version'],text=True).strip(),
                sta_sha256=sha256(args.sta.resolve()),
                netlist_sha256=sha256(prepared/'power.v'),liberty_sha256=sha256(args.liberty),
                capture_manifest_sha256=sha256(activity/'manifest.json'))
    (output/'results.json').write_text(json.dumps(result,indent=2)+'\n')


if __name__ == '__main__':
    main()

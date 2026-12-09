#!/usr/bin/env python3
"""Reproduce the final CMU and tuned-TCU component area/timing estimates."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess

from cmu_fused_compare import sha256

TARGETS = {'cmu_core': ('VX_cmu_core_top', 400), 'tcu_physical': ('VX_tcu_physical_top', 400)}


def reconstraint(text, mhz):
    for name, value in [('target_period',1000/mhz),('target_uncertainty',20/mhz),('target_io_delay',50/mhz)]:
        text, count = re.subn(r'^set '+name+r'\s+[^\n]+',f'set {name} {value}',text,flags=re.M)
        if count != 1:
            raise ValueError(f'missing resolved constraint: {name}')
    return text


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--tools', required=True, type=Path, help='parent of yosys, sv2v and sta installations')
    ap.add_argument('--output', required=True, type=Path)
    ap.add_argument('--targets', nargs='+', choices=list(TARGETS), default=list(TARGETS))
    args = ap.parse_args()
    output=args.output.resolve(); output.mkdir(parents=True,exist_ok=False)
    build=Path.cwd(); source=Path(re.search(r'^VORTEX_HOME\s*\?=\s*(.+)$',Path('config.mk').read_text(),re.M)[1])
    tools=args.tools.resolve()
    manifest=dict(clock_mhz=400,complete=False,commands=[],tools={},targets={},
                  revision=subprocess.check_output(['git','-C',str(source),'rev-parse','HEAD'],text=True).strip())
    (output/'source.diff').write_text(subprocess.check_output(['git','-C',str(source),'diff','HEAD'],text=True))
    for name,option in [('yosys','-V'),('sv2v','--version'),('sta','-version')]:
        manifest['tools'][name]=subprocess.check_output([str(tools/name/'bin'/name),option],text=True).strip()
    for target in args.targets:
        top,mapping_clock = TARGETS[target]
        prefix='physical_'+target
        directory=build/'hw/syn/yosys'/f'{prefix}_{top}'
        if directory.exists():
            raise ValueError(f'reuse forbidden: {directory}; use a fresh build directory')
        destination=output/target;destination.mkdir()
        cmd=['make','-C','hw/syn/yosys/dut',target,'TARGET=techmap',f'PREFIX={prefix}',f'CLOCK_FREQ={mapping_clock}',
             f'SV2V_PATH={tools/"sv2v"}',f'YOSYS_PATH={tools/"yosys"}',f'STA_PATH={tools/"sta"}',
             'CONFIGS=-DVX_CFG_DISPATCH_QUEUE_SIZE=8','ABC_COMB_DCH=1']
        manifest['commands'].append(cmd)
        with (destination/'synthesis.log').open('w') as log:
            subprocess.run(cmd,stdout=log,stderr=subprocess.STDOUT,check=True)
        mapped=directory/'out'/f'{top}_mapped.v'
        sdc=destination/'clock.sdc'
        sdc.write_text(reconstraint((directory/'out'/f'{top}.resolved.sdc').read_text(),400))
        lib=build/'hw/syn/libs/asap7/lib/asap7_rvt_tt.lib'
        env=dict(os.environ,LIB_TGT=str(lib),NETLIST=str(mapped),TOP=top,SDC_FILE=str(sdc),RPT_DIR=str(destination))
        with (destination/'sta.log').open('w') as log:
            subprocess.run([str(tools/'sta/bin/sta'),str(source/'ci/cmu_power_sta.tcl')],env=env,stdout=log,stderr=subprocess.STDOUT,check=True)
        log=(destination/'sta.log').read_text()
        if re.search(r'(^|\n)Error:',log):
            raise ValueError('OpenSTA reported an error')
        slack=float(re.search(r'worst slack max ([-\d.]+)',(destination/'worst_slack.rpt').read_text())[1])
        if slack < 0:
            raise ValueError(f'{target} fails 400 MHz timing: {slack}')
        for name in ('stat_lib.rpt','sram_area.rpt','yosys.log'):
            shutil.copy2(directory/'reports'/name,destination/name)
        manifest['targets'][target]=dict(top=top,mapping_clock_mhz=mapping_clock,slack_ns=slack,
                                         netlist_sha256=sha256(mapped),liberty_sha256=sha256(lib))
    manifest['complete']=True
    manifest['files']={str(p.relative_to(output)):sha256(p) for p in output.rglob('*') if p.is_file()}
    (output/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')


if __name__ == '__main__':
    main()

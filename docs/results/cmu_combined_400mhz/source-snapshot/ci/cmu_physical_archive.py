#!/usr/bin/env python3
"""Package accepted physical evidence and verify every archived file by SHA256."""
import argparse
import gzip
import json
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile

from cmu_fused_compare import sha256


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    for name in ('cmu_synthesis','tcu_synthesis','cmu_prepared','tcu_prepared','cmu_analysis','wgmma_analysis',
                 'cmu_activity','wgmma_activity','memory','opensta_source','liberty','validation','output'):
        ap.add_argument('--'+name.replace('_','-'),type=Path,required=True)
    args=ap.parse_args()
    args.output.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='cmu-evidence-') as temporary:
        root=Path(temporary)
        def copy(source,dest):
            dest=root/dest; dest.parent.mkdir(parents=True,exist_ok=True)
            shutil.copy2(source,dest)
        def compressed(source,dest):
            dest=root/dest; dest.parent.mkdir(parents=True,exist_ok=True)
            with source.open('rb') as src,gzip.GzipFile(str(dest),'wb',mtime=0) as dst:
                shutil.copyfileobj(src,dst)
        for backend,target in [('cmu','cmu_core'),('tcu','tcu_physical')]:
            directory=getattr(args,backend+'_synthesis')
            manifest=json.loads((directory/'manifest.json').read_text())
            if not manifest['complete'] or manifest['targets'][target]['slack_ns'] < 0:
                raise ValueError('synthesis is incomplete or fails 400 MHz')
            for name in ('manifest.json','source.diff'):
                copy(directory/name,f'synthesis/{backend}/{name}')
            for source in (directory/target).iterdir():
                if source.is_file():
                    copy(source,f'synthesis/{backend}/{target}/{source.name}')
            top=manifest['targets'][target]['top']
            mapped=directory.parent/'hw/syn/yosys'/f'physical_{target}_{top}'/'out'
            for name in (f'{top}.json',f'{top}_mapped.json',f'{top}_mapped.v','abc_map.script','synth.ys'):
                if (mapped/name).is_file():
                    compressed(mapped/name,f'synthesis/{backend}/netlist/{name}.gz')
                else:
                    copy(directory/'netlist'/(name+'.gz'),f'synthesis/{backend}/netlist/{name}.gz')
            prepared=getattr(args,backend+'_prepared')
            for name in ('registers.json','power.v','power.json','input.json','prepare.ys','prepare.log'):
                compressed(prepared/name,f'prepared/{backend}/{name}.gz')
        for backend in ('cmu','wgmma'):
            activity=getattr(args,backend+'_activity')
            capture=json.loads((activity/'manifest.json').read_text())
            if not capture['complete']:
                raise ValueError('capture incomplete')
            for source in activity.iterdir():
                if source.is_file() and not source.name.endswith('.saif.gz'):
                    copy(source,f'activity/{backend}/{source.name}')
            analysis=getattr(args,backend+'_analysis')
            if not json.loads((analysis/'results.json').read_text())['complete']:
                raise ValueError('power incomplete')
            for source in analysis.rglob('*'):
                if source.is_file():
                    copy(source,f'power/{backend}/{source.relative_to(analysis)}')
        for source in args.memory.iterdir():
            if source.is_file():
                copy(source,'memory/'+source.name)
        compressed(args.liberty,'library/asap7_rvt_tt.lib.gz')
        for source in args.validation.iterdir():
            if source.is_file():
                copy(source,'validation/'+source.name)
        for name in ('power_energy.csv','power_energy.json','area_timing.csv','rtl_simx_parity.csv'):
            copy(args.output/name,'summary/'+name)
        source_root=Path(__file__).resolve().parent.parent
        for name in ('LICENSE','manifest.txt'):
            copy(source_root/'hw/syn/libs/asap7'/name,'library/'+name)
        copy(source_root/'hw/syn/libs/asap7/prepare.py','source/hw/syn/libs/asap7/prepare.py')
        copy(source_root/'LICENSE','source/LICENSE')
        # Source files supplement the pre-commit tracked diff, which omits new files.
        sources=[*source_root.glob('ci/cmu_*power*'),*source_root.glob('ci/cmu_physical_*.py'),source_root/'ci/test_cmu_power.py',source_root/'ci/cmu_fused_compare.py',
                 *source_root.glob('ci/cmu_combined_*.py'),source_root/'ci/cmu_optimization_compare.py',
                 source_root/'VX_config.toml',source_root/'VX_types.toml',source_root/'VERSION',source_root/'sw/kernel/include/vx_cmu.h',
                 *source_root.glob('hw/rtl/cmu/*'),*source_root.glob('sim/simx/cmu/*'),*source_root.glob('tests/regression/cmu_fused/*'),
                 *source_root.glob('hw/syn/wrappers/*.sv'),source_root/'hw/rtl/libs/VX_power_ram_monitor.sv',
                 source_root/'ci/test_tcu_lane_mask.py']
        for source in sources:
            if source.is_file():
                copy(source,'source/'+str(source.relative_to(source_root)))
        (root/'source/final.diff').write_text(subprocess.check_output(['git','-C',str(source_root),'diff','HEAD'],text=True))
        provenance=dict(
            source_revision=subprocess.check_output(['git','-C',str(source_root),'rev-parse','HEAD'],text=True).strip(),
            cudd_revision='f54f533303640afd5dbe47a05ebeabb3066f2a25',
            opensta_source='https://github.com/The-OpenROAD-Project/OpenSTA',
            opensta_revision=subprocess.check_output(['git','-C',str(args.opensta_source),'rev-parse','HEAD'],text=True).strip(),
            note='Filtered mapped SAIFs are retained for exact power replay. Full-chip RTL SAIFs are reproducible from capture commands; their checksums are in the capture manifests. Source revision plus diff and new source files record the uncommitted measurement state.')
        (root/'provenance.json').write_text(json.dumps(provenance,indent=2)+'\n')
        files={str(p.relative_to(root)):sha256(p) for p in sorted(root.rglob('*')) if p.is_file()}
        (root/'checksums.json').write_text(json.dumps(files,indent=2)+'\n')
        archive=args.output/'evidence.tar.gz'
        with tarfile.open(archive,'w:gz') as tar:
            for source in sorted(root.rglob('*')):
                if source.is_file():
                    info=tar.gettarinfo(str(source),str(source.relative_to(root)))
                    info.mtime=0; info.uid=info.gid=0; info.uname=info.gname=''
                    with source.open('rb') as stream: tar.addfile(info,stream)
        with tarfile.open(archive,'r:gz') as tar:
            import hashlib
            for name,digest in files.items():
                if hashlib.sha256(tar.extractfile(name).read()).hexdigest() != digest:
                    raise ValueError('archive checksum mismatch: '+name)
        (args.output/'evidence.json').write_text(json.dumps(dict(archive=archive.name,sha256=sha256(archive),files=len(files),**provenance),indent=2)+'\n')
        print(f'Verified {len(files)} files, {archive.stat().st_size} bytes')


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""Restore large evidence files, verify archived source, and audit the combined CMU study."""
import argparse
import gzip
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys


def digest(path):
    value = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(4 * 1024 * 1024), b''):
            value.update(chunk)
    return value.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--eda-evidence', action='store_true')
    parser.add_argument('--sta', type=Path)
    args = parser.parse_args()
    root = Path(__file__).resolve().parent.parent
    evidence = root / 'docs/results/cmu_combined_400mhz'
    checksums = json.loads((evidence / 'checksums.json').read_text())
    storage = json.loads((evidence.parent / 'cmu_combined_400mhz-storage.json').read_text())
    for name, record in storage.items():
        compressed = evidence / record['compressed']
        if digest(compressed) != record['compressed_sha256']:
            raise ValueError('compressed evidence checksum mismatch: ' + name)
        target = evidence / name
        if target.exists():
            if digest(target) != checksums[name]:
                raise ValueError('existing evidence checksum mismatch: ' + name)
            continue
        temporary = target.with_name(target.name + '.restoring')
        try:
            with gzip.open(compressed, 'rb') as source, temporary.open('wb') as destination:
                shutil.copyfileobj(source, destination)
            if digest(temporary) != checksums[name]:
                raise ValueError('restored evidence checksum mismatch: ' + name)
            temporary.replace(target)
        finally:
            temporary.unlink(missing_ok=True)
    sources = json.loads((evidence / 'source-files.json').read_text())
    for name, expected in sources.items():
        if digest(root / name) != expected:
            raise ValueError('source differs from archived study: ' + name)
    print(f'PASS: {len(sources)} source files match the archived study.', flush=True)
    command = [sys.executable, str(evidence / 'verify_results.py')]
    if args.eda_evidence:
        command.append('--eda-evidence')
    if args.sta:
        command += ['--sta', str(args.sta.resolve())]
    subprocess.run(command, check=True)


if __name__ == '__main__':
    main()

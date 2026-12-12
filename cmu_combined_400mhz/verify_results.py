#!/usr/bin/env python3
"""Run the physical-study verifier at the path printed in the submitted report."""
from pathlib import Path
import runpy


if __name__ == '__main__':
    runpy.run_path(str(Path(__file__).resolve().parents[1] / 'ci/cmu_combined_verify.py'),
                  run_name='__main__')

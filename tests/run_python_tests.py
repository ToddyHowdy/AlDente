#!/usr/bin/env python3
"""Run the Python regressions against a built native capture inspector."""
import argparse
from pathlib import Path
import subprocess
import sys

TESTS = Path(__file__).resolve().parent
PURE = ('recovery', 'object_ranges', 'session', 'asset_database', 'clean_exports', 'launcher')
NATIVE = ('materials', 'terrain', 'water', 'lighting')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('inspector', type=Path)
    args = parser.parse_args()
    inspector = args.inspector.resolve()
    if not inspector.is_file():
        parser.error('Build aldente-inspect before running the tests')
    # test_capture.py is already registered with CTest.
    for name in (*PURE, *NATIVE):
        command = [sys.executable, str(TESTS / f'test_{name}.py')]
        if name in NATIVE:
            command.append(str(inspector))
        subprocess.run(command, check=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())

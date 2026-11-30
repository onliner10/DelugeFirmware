#! /usr/bin/env python3
"""`./dbt tidy ...` - the strict clang-tidy gate (scripts/tidy_gate.py)."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from tidy_gate import argparser as _argparser
from tidy_gate import main as _main


def argparser():
    return _argparser()


def main() -> int:
    return _main(sys.argv[1:])


if __name__ == "__main__":
    sys.exit(main())

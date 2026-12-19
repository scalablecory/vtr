#!/usr/bin/env python3
"""Configure native Tidy compile databases on a cold GitHub checkout; build no images."""
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from tidy_profiles import TIDY_CROSS  # noqa: E402


def main():
    for preset in sorted(set(TIDY_CROSS.values())):
        subprocess.run(['cmake', '--preset', preset], cwd=ROOT, check=True)


if __name__ == '__main__':
    main()

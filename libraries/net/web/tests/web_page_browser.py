#!/usr/bin/env python3
"""Pages made from pieces in a real browser: does it find each value where the compiler said?

    web_page_browser.py PROGRAM [--seed N] [--count N]

PROGRAM (web_page_browser.cpp) draws pieces at random; the browser reads each with a harmless
value and with a hostile one, and web_page_browser.html compares what it finds. Exit status: 0
when only the values differ; 1 not; 77 without a browser, a skip for ctest."""
import argparse
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
TOOLS = HERE.parents[3] / 'tools'
sys.path[:0] = [str(TOOLS / 'browser'), str(TOOLS / 'netns')]
import run_dir  # noqa: E402
import run_page  # noqa: E402


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('program', metavar='PROGRAM')
    parser.add_argument('--seed', type=int, default=1)
    parser.add_argument('--count', type=int, default=4000)
    args = parser.parse_args(argv)
    pieces = Path(run_dir.make('web-page')) / 'pieces.json'
    with open(pieces, 'wb') as out:
        subprocess.run([args.program, str(args.seed), str(args.count)], stdout=out, check=True,
                       timeout=60)
    return run_page.main(['--mount', '/', str(HERE), '--mount', '/pieces.json', str(pieces),
                          'web_page_browser.html'])


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))

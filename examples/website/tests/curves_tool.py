#!/usr/bin/env python3
"""Contour's curves of two builds of the website side by side, and what a step of them costs.

    curves_tool.py compare OLD [NEW]    are the curves the same, to the pixel?
    curves_tool.py time [SITE] [--parts]    a knob's step and a moving line's, in milliseconds

OLD, NEW and SITE are folders of a built site, those with index.html; NEW and SITE are the one of
the preset wasm unless they are given. Keep a copy of that one before a change to the drawing
(ink/, curve_ink.js, contour_chart.js, raster), and compare after it.

compare draws Contour's page and the first page in both, at many settings of the knobs, in light
and dark and at four sizes of a pixel, in two to three minutes. It prints each picture that is other
(twenty at most, --all for every one) and their sum. time prints the median of 120 steps at two
sizes, with --parts also the calls in which the time goes; only on a quiet machine is it worth
writing down (the skill `measure`). --quick is a few pictures or steps, for the tool's own test.

Exit status: 0; for compare 1 when a picture is other; 2 when a folder is no site, or the browser
failed; 77 without a browser. Tests: curves_tool_test.py; mutations: mutations.json."""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
BUILT = ROOT / 'build/wasm/vtr/website/site/vtr'
NO_BROWSER = 77  # run_page.py's
MOST = 20  # pictures that are printed


def visit(page, sites, asked, timeout):
    """(status, text): what PAGE of this folder reports with SITES, {prefix: folder}, mounted."""
    mounts = ['--mount', '/', str(HERE)]
    for prefix, folder in sites.items():
        mounts += ['--mount', prefix, str(folder), '--mount', prefix + '/',
                   str(folder / 'index.html')]
    if asked:
        page += '?' + '&'.join(asked)
    with tempfile.TemporaryDirectory() as folder:
        out = os.path.join(folder, 'said.txt')
        run = subprocess.run([sys.executable, str(ROOT / 'tools/browser/run_page.py'), *mounts,
                              '--expect', out, '--write-expected', '--timeout', str(timeout),
                              page], capture_output=True, text=True, check=False)
        if run.returncode == 0:
            return 0, Path(out).read_text(encoding='utf-8')
    return NO_BROWSER if run.returncode == NO_BROWSER else 2, run.stdout + run.stderr


def compared(text, every):
    """(status, lines) for the report of curves_compare.html: a line a picture, then the sum."""
    *others, total = text.splitlines()
    shown = others if every else others[:MOST]
    more = ['and %d more (--all)' % (len(others) - len(shown))] if len(shown) < len(others) else []
    return int(bool(others)), [*shown, *more, total]


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command', required=True)
    one = commands.add_parser('compare')
    one.add_argument('old', type=Path)
    one.add_argument('new', type=Path, nargs='?', default=BUILT)
    one.add_argument('--all', action='store_true')
    two = commands.add_parser('time')
    two.add_argument('site', type=Path, nargs='?', default=BUILT)
    two.add_argument('--parts', action='store_true')
    for each in (one, two):
        each.add_argument('--quick', action='store_true')
    args = parser.parse_args(argv)
    sites = {'/old': args.old, '/vtr': args.new} if args.command == 'compare' else {
        '/vtr': args.site}
    for folder in sites.values():
        if not (folder / 'contour.html').is_file():
            print('curves_tool: %s is no built site: it has no contour.html' % folder)
            return 2
    asked = [name for name in ('quick', 'parts') if getattr(args, name, False)]
    status, text = visit('curves_%s.html' % args.command, sites, asked, 300)
    if status or args.command == 'time':
        print(text, end='')
        return status
    status, lines = compared(text, args.all)
    print('\n'.join(lines))
    return status


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))

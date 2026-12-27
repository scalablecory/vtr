#!/usr/bin/env python3
"""The tests that the website passes before it is published: one list, for a person and for
.github/workflows/website.yml.

    check_site.py [-j N]    all of them, N at a time (6), each page in both letters
    check_site.py STEP      those of one step, as the workflow runs them
    check_site.py failed    what the failed ones say, as notes at the workflow's run
    check_site.py audit     website_audit_test alone, and what it says. Per page, width and letters:
                            words that cannot be read, what is wider than the window, controls
                            under 24 pixels high, type under 12 (tools/browser/words.py --sizes)

Before a publication run the first here: it builds the site and says in a minute or two what would
fail there. A page test runs twice on Windows' Edge, the second time with the letters of GitHub's
runner (tools/browser/letters.js); on the runner itself once. Exit status: 0 all passed, 1 not.
Tests: tests/check_site_test.py; mutations: tests/mutations.json."""
import argparse
import glob
import os
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools/browser'))
import browser  # noqa: E402

# What a step is about, its preset and its tests, in the workflow's order. A test of the pages that
# is in none is refused by check_site_test.py.
STEPS = {
    'tree': ('What the pages are made of', 'linux-clang',
             ('website_colors_runs', 'website_make_test', 'website_lists_make_test',
              'website_check_test')),
    'first': ('The first page, and keys', 'wasm', ('website_first_test', 'website_keys_test')),
    'hello': ('The page of hello-web', 'wasm', ('website_hello_test',)),
    'lists': ('The libraries and the boards', 'wasm', ('website_lists_test',)),
    'studio': ('The theme studio', 'wasm',
               ('theme_studio_page_test', 'theme_studio_keys_test', 'theme_studio_steady_test')),
    'contour': ('The page of Contour, without a sound', 'wasm',
                ('website_contour_looks_test', 'website_curves_test', 'contour_page_test',
                 'contour_live_page_test')),
    'settings': ("A person's settings: no scripts, less motion, a wide screen; what is too small",
                 'wasm', ('website_bare_test', 'website_calm_test', 'theme_studio_screen_test',
                          'website_audit_test')),
    'sound': ('The page of Contour, played', 'wasm',
              ('website_contour_test', 'website_level_test')),
}
# No runner has passed these yet. There they say what fails and stop no publication.
UNTRIED = ('contour', 'settings', 'sound')
# These look at nothing that letters change, or, the audit, at both kinds by itself.
ONE_LETTERS = ('contour_page_test', 'contour_live_page_test', 'website_calm_test',
               'website_audit_test')

# GitHub shows ten notes of a step, each of at most 64 KB.
MOST_NOTES = 10
MOST_LINES = 60
MOST_WIDE = 400


def tests(step, runner_letters):
    """The names of the ctest tests of STEP, with RUNNER_LETTERS also those in these."""
    _, preset, names = STEPS[step]
    more = [name + '_runner' for name in names
            if runner_letters and preset == 'wasm' and name not in ONE_LETTERS]
    return [*names, *more]


def run(steps, jobs, runner_letters, call=subprocess.call):
    """Runs the tests of STEPS, those of a preset together; True when all passed."""
    good = True
    for preset in dict.fromkeys(STEPS[step][1] for step in steps):
        names = [name for step in steps if STEPS[step][1] == preset
                 for name in tests(step, runner_letters)]
        good &= call([sys.executable, str(ROOT / 'tools/check.py'), 'test', ','.join(names),
                      '-p', preset, '-j', str(jobs)]) == 0
    return good


def said(log):
    """What the text LOG of a failed test, build or configuration says of the fault, in lines."""
    lines = re.sub(r'\x1b\[[0-9;]*m', '', log).splitlines()
    # ctest -V has what the test prints twice, once behind its number, and words of its own.
    inside = [line.partition(': ')[2] for line in lines if re.match(r'\d+: ', line)]
    if inside:
        lines = [line for line in inside
                 if not re.match('(Test command|Working Directory|Test timeout computed)', line)]
    else:
        first = [i for i, line in enumerate(lines)
                 if re.search(r'FAILED: |error: |CMake Error', line)]
        # Below "FAILED:" is the whole command, a screen of options.
        lines = [line for line in lines[first[0]:] if not re.match('(ccache |: && )', line)
                 ] if first else lines
    if len(lines) > MOST_LINES:
        half = MOST_LINES // 2
        lines = [*lines[:half], '... %d lines ...' % (len(lines) - 2 * half), *lines[-half:]]
    return [line.replace(str(ROOT) + '/', '').replace(str(Path.home()), '~')[:MOST_WIDE]
            for line in lines]


def note(title, lines):
    """A note at the run, in the form that a workflow prints (GitHub, "Workflow commands")."""
    def escaped(text):
        return text.replace('%', '%25').replace('\r', '%0D').replace('\n', '%0A')
    title = escaped(title).replace(':', '%3A').replace(',', '%2C')
    return '::error title=%s::%s' % (title, escaped('\n'.join(lines)))


def notes(logs):
    """The notes for LOGS, (name of the file, text): one for each test or build, of its newest,
    and what is over in the last."""
    newest = {}
    for file, text in sorted(logs):  # NAME.failed-DATE-TIME.log, a build's with its .TARGETS
        found = re.fullmatch(r'(?:[\w-]+?-test-)?(.*?)\.failed-[\d-]+(\..+)?\.log', file)
        newest[(found[1] + (found[2] or '').replace('.', ' ')) if found else file] = text
    names = list(newest)
    alone = names if len(names) <= MOST_NOTES else names[:MOST_NOTES - 1]
    out = [note(name + ' failed', said(newest[name])) for name in alone]
    if len(alone) < len(names):
        out.append(note('%d more failed' % (len(names) - len(alone)), names[len(alone):]))
    return out


def failed():
    """Prints the notes, and tells the workflow's next steps whether there are any."""
    logs = [(os.path.basename(path), Path(path).read_text(encoding='utf-8', errors='replace'))
            for path in glob.glob(str(ROOT / 'build/logs/*.failed-*.log'))]
    for each in notes(logs):
        print(each)
    if 'GITHUB_OUTPUT' in os.environ:
        with open(os.environ['GITHUB_OUTPUT'], 'a', encoding='utf-8') as f:
            f.write('any=%s\n' % ('true' if logs else 'false'))


def audit(jobs, call=subprocess.call):
    """Builds the site and looks at each page of it; the exit status of what failed, or 0."""
    built = [sys.executable, str(ROOT / 'tools/check.py'), 'build', '-p', 'wasm', 'website']
    looked = [sys.executable, str(ROOT / 'tools/browser/words.py'), '--sizes', '-j', str(jobs),
              '--site', str(ROOT / 'build/wasm/vtr/website/site')]
    return call(built) or call(looked)


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('step', nargs='?', choices=[*STEPS, 'failed', 'audit'])
    parser.add_argument('-j', '--jobs', type=int, default=6)
    args = parser.parse_args(argv)
    if args.step == 'failed':
        failed()
        return 0
    if args.step == 'audit':
        return audit(args.jobs)
    begun = time.monotonic()
    good = run([args.step] if args.step else list(STEPS), args.jobs, browser.find() == 'edge')
    print('the website %s (%.0f s)' % ('passes' if good else 'FAILS', time.monotonic() - begun))
    return 0 if good else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))

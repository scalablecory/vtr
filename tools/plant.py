#!/usr/bin/env python3
"""Shows that `check.py precheck COMPONENT` still finds what it is for: plants four faults in the
component, one at a time, and looks for the text that each must bring.

    tools/plant.py precheck COMPONENT

For a change to precheck itself (.claude/rules/tools.md): once before it and once after. The
faults: a frame budget that is missing, a guide without its first heading, a public header that
does not compile, a coroutine that is a lambda with a capture. First it runs precheck on the tree
as it is: one that fails already would hide what a fault brings. A line for each fault:

    [found]        its text is there
    [not found]    precheck passed
    [wrong plant]  precheck failed, but by something else: that line follows, and the output is
                   in build/logs/plant-precheck-COMPONENT-N.log
    [skip]         the component has nothing to plant it in

and at the end how many of the four were found. It takes five runs of precheck, some minutes. A
fault is written as mutate.py writes a mutant: the file is put back whatever happens, a build or
commit beside it is refused, and after a kill `tools/mutate.py --restore` puts it back.

Exit: 0 every fault that could be planted was found, 1 one was not, 2 nothing was planted."""
import argparse
import json
import os
from pathlib import Path
import re
import signal
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check  # noqa: E402
from mutate import apply  # noqa: E402
from mutate import contain  # noqa: E402

LIMIT = 900  # seconds for one precheck
KEY = 'GNU-Debug-async'  # linux-gcc's budgets
LAMBDA = '''
#include <coroutine>
namespace {
struct planted_task {
  struct promise_type {
    planted_task get_return_object() { return {}; }
    std::suspend_never initial_suspend() noexcept { return {}; }
    std::suspend_never final_suspend() noexcept { return {}; }
    void return_void() {}
    void unhandled_exception() {}
  };
};
[[maybe_unused]] void planted(int n) {
  [n]() -> planted_task {
    static_cast<void>(n);
    co_return;
  }();
}
} // namespace
'''


def smallest(paths):
    return min(paths, key=lambda p: (p.stat().st_size, p), default=None)


def budget(d):
    """(file, what to replace, with what, the text that precheck must print) of a frame budget that
    is missing, or None. The others give the same for theirs."""
    for path in sorted((d / 'tests').glob('*frames*.json')):
        budgets = json.loads(path.read_text(encoding='utf-8')).get('budgets', {}).get(KEY, {})
        m = re.search(r'( *"%s": \{\n)( *"([^"]+)": \d+,\n)' % KEY, path.read_text(
            encoding='utf-8'))
        if len(budgets) > 1 and m:
            return path, m.group(0), m.group(1), r'%s: \d+ B, no budget' % re.escape(m.group(3))
    return None


def guide(d):
    path = d / 'USAGE.md'
    m = path.is_file() and re.search(r'^## .*\n', path.read_text(encoding='utf-8'), re.M)
    return (path, '\n' + m.group(0), '\n', r'USAGE\.md: no section ') if m else None


def header(d):
    path = smallest((d / 'include').rglob('*.hpp'))
    text = path and path.read_text(encoding='utf-8')
    # Other checks compile it too: the text is that of the one which compiles each header alone.
    return (path, '#pragma once\n', '#pragma once\nextern vtr_planted_type planted;\n',
            r'(?m)^\[FAIL\] sweep --alone: ') \
        if text and text.count('#pragma once\n') == 1 else None


def coroutine(d):
    path = smallest((d / 'tests').glob('*.cpp'))
    if path is None:
        return None
    last = path.read_text(encoding='utf-8')
    return path, last, last + LAMBDA, 'cppcoreguidelines-avoid-capturing-lambda-coroutines'


FAULTS = (('a frame budget that is missing', budget),
          ('a guide without its first heading', guide),
          ('a public header that does not compile', header),
          ('a coroutine that is a lambda with a capture', coroutine))


def precheck(name, which=0):
    """(exit status, output), kept in build/logs/ for each fault, `which` of them, and for none."""
    log = check.log_path('plant-precheck-%s-%d' % (name, which))
    status, out, _ = check.run([sys.executable, 'tools/check.py', 'precheck', name], log,
                               timeout=LIMIT)
    return status, out


def first_failure(out):
    return next((l.strip() for l in out.splitlines() if l.lstrip().startswith(
        ('[FAIL]', '[REFUSED]'))), 'without a [FAIL] line')


def verdict(status, out, wanted):
    """('found', '') and the other words of the lines, with what else is to be said."""
    if status and re.search(wanted, out):
        return 'found', ''
    if status:
        return 'wrong plant', ': no text like %r, but %s' % (wanted, first_failure(out))
    return 'not found', ': precheck passed'


def plant(root, name, d, run=precheck, tell=print):
    """Plants each fault in the component at `d`; the exit status."""
    tree = apply.Tree(str(root))
    lock, holder = apply.take_lock(tree)
    if lock is None:
        tell('[REFUSED] tools/mutate.py (PID %s) is changing this checkout\'s sources' % holder)
        return 2
    with lock:
        status, out = run(name)
        if status:
            tell('[REFUSED] precheck %s fails without a fault, so nothing is planted: %s' % (
                name, first_failure(out)))
            return 2
        found = planted = 0
        for which, (what, make) in enumerate(FAULTS, 1):
            fault = make(d)
            if fault is None:
                tell('[skip] %s: nothing in %s to plant it in' % (what, name))
                continue
            path, old, new, wanted = fault
            rel = str(path.relative_to(root))
            start = time.monotonic()
            answer, why = apply.with_mutant({'file': rel, 'from': old, 'to': new}, tree,
                                            lambda _, which=which: run(name, which))
            word, more = ('wrong plant', ': ' + why) if why else verdict(*answer, wanted)
            planted, found = planted + 1, found + (word == 'found')
            tell('[%s] %s, in %s%s (%.1f s)' % (word, what, rel, more, time.monotonic() - start))
        whole = apply.check_restored(tree)
    tell('%d of %d faults found, %d not planted' % (found, planted, len(FAULTS) - planted))
    return 2 if not planted else int(found < planted or not whole)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    ap.add_argument('what', choices=['precheck'])
    ap.add_argument('component', metavar='COMPONENT')
    a = ap.parse_args(argv)
    d = check.component_dir(a.component)
    if not d:
        print('[FAIL] no component %r' % a.component)
        return 2
    # As Ctrl-C does: the file is put back on the way out.
    signal.signal(signal.SIGTERM, contain.stop)
    try:
        return plant(Path(check.ROOT), a.component, Path(check.ROOT, d), tell=lambda line: print(
            line, flush=True))
    except (KeyboardInterrupt, contain.Stop):
        print('plant: stopped; the file is as it was')
        return 130


if __name__ == '__main__':
    sys.exit(main())

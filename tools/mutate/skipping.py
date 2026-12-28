"""A test program with a case that skips on this machine judges none of the entries that run it
whole, one case being enough. That is told before the mutants are compiled: the baselines of the
tests whose source says SKIP run first, and one that skips names the case, and the cases of which
the entries' "filter" can name one. A test's source is found by its name (`parse_seam_test` is of
parse_seam_test.cpp or seam_test.cpp); one with another name, a script and an entry with a filter
wait for the baselines after the compile."""
import os
import re
import sys

from . import since

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import cmake_tests  # noqa: E402

SKIP = re.compile(r'\bSKIP\(')
# tools/testing's line for a case, in ctest's log after the number of the test.
CASE = re.compile(r'^\s*(?:\d+: )?SKIPPED: (.+?)\s*$', re.M)
SHOWN = 8  # cases that a proposal names


def sources(test, root):
    """The texts of the sources that the test's name says are its own."""
    out = []
    for path in sorted(since.tracked(root)):
        stem, dot, end = os.path.basename(path).partition('.')
        if end == 'cpp' and dot and stem.endswith('_test') and (
                test == stem or test.endswith('_' + stem)):
            with open(os.path.join(root, path), encoding='utf-8', errors='replace') as f:
                out.append(f.read())
    return out


def first(muts, root):
    """Those of the entries `muts` that run a whole test in which a case may skip."""
    may, out = {}, []
    for m in muts:
        test = m.get('test')
        if m.get('cmd') or m.get('filter') or not test or ',' in test:
            continue
        if test not in may:
            may[test] = any(SKIP.search(text) for text in sources(test, root))
        out += [m] * may[test]
    return out


def proposal(m, out, count, root):
    """The lines that say what to do about `count` entries whose oracle is that of `m`, which
    skipped here and printed `out`; none when it names no case, or has no other."""
    skipped = list(dict.fromkeys(CASE.findall(out)))
    if m.get('cmd') or m.get('filter') or not skipped:
        return []
    others = [c for text in sources(m['test'], root) for _, c in cmake_tests.case_names(text)
              if c not in skipped]
    said = ['    skips here: %s' % ', '.join('"%s"' % c for c in skipped)]
    if not others:
        return said
    return said + [
        '    %d entr%s without a "filter" cannot be judged here for it: give each the case that '
        'kills it, "filter": one of %s%s' % (
            count, 'y' if count == 1 else 'ies', ', '.join('"%s"' % c for c in others[:SHOWN]),
            ' and %d more' % (len(others) - SHOWN) if len(others) > SHOWN else '')]

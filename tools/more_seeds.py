#!/usr/bin/env python3
"""`tools/more_seeds.py FILE:LINE [--seeds 300] [--first N] [-p PRESET] [--target TARGET]`: runs a
test's loop over seeds with many more of them, and lists the seeds that fail with the first line of
each.

LINE is the loop's own, `for (T seed = A; seed < B; ++seed)`, whatever its variable is called. A
copy of the source, in build/more_seeds/, has a loop of one round in its place, whose seed is given
by the environment; it is linked as the preset links the test. Each seed is then a process of its
own, so that one which crashes or hangs hides no other, with the one TEST_CASE that holds the loop,
or the whole program for a loop in a function. The tree and the preset's build stay as they are.

What fails after the loop is listed apart: a test that asks there for a sum over all its seeds
("one of them lost a packet") fails with one seed alone, and that says nothing about the seed.

A loop that is not of that form, a source that does not build and a loop that no process reached are
said to be not looked at, and nothing passes (exit 2). A `sim::search` needs no copy:
VTR_SEEDS=301-30000 runs those seeds, VTR_SEED=6 one. Exit 0: every seed passed; 1: some failed.

`tools/more_seeds.py TEST --seed N[,N] --at REV [--case TEXT] [-p PRESET]`: whether a fault that a
`sim::search` of TEST found at a seed is new. TEST is built here and in a temporary worktree of REV
with the files of today's test folder in the place of its own, and today's `vtr_test` of it
(tools/build_at.py). Each seed has a line that says which rule broke. Exit 0: REV breaks none at
these seeds; 1: it does; 2: not looked at, as when a run reached no search or REV's libraries
cannot compile today's test."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
import re
import shutil
import signal
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path[:0] = [os.path.join(ROOT, 'tools'), os.path.join(ROOT, 'tools', 'size')]
import check  # noqa: E402
import cmake_tests  # noqa: E402  the TEST_CASE names
import linked  # noqa: E402  the commands of the program
from mutate import held  # noqa: E402
import once  # noqa: E402
import processors  # noqa: E402
import size_check  # noqa: E402  C++ without its comments and strings

LOOP = re.compile(r'\bfor\s*\(\s*(?P<type>[A-Za-z_][\w:]*(?:\s+[A-Za-z_]\w*)*)\s+(?P<name>\w+)\s*='
                  r'\s*(?P<first>[^;]+);\s*(?P=name)\s*(?:<=?|!=)[^;]*;\s*'
                  r'(?:\+\+\s*(?P=name)|(?P=name)\s*\+\+)\s*\)')
# Before everything that the source includes. The mark is a file: a test may keep what its own
# children print, and the loop may be in one of them.
PRELUDE = '''#include <cstdio>
#include <cstdlib>
namespace vtr_more_seeds {
inline unsigned long long one() {
  if (std::FILE* f = std::fopen(std::getenv("VTR_MORE_SEEDS_MARK"), "a")) {
    std::fputs("reached\\n", f);
    std::fclose(f);
  }
  return std::strtoull(std::getenv("VTR_MORE_SEEDS_SEED"), nullptr, 10);
}
} // namespace vtr_more_seeds
'''


class Bad(Exception):
    """What was asked cannot be looked at."""


class Loop:
    """The loop over seeds at line `line` of the C++ `text`: `first`, the number that it starts
    with, or None; `case`, the TEST_CASE that holds it, or None; `end`, its last line; `copy`, the
    text with one round in its place, on the same lines."""

    def __init__(self, text, line):
        rows = text.split('\n')
        if not 1 <= line <= len(rows):
            raise Bad('the file has %d lines' % len(rows))
        code = size_check.blank(text)[0]
        start = sum(len(r) + 1 for r in rows[:line - 1])
        here = code[start:start + len(rows[line - 1])]
        if re.search(r'\bsearch\s*\(', here):
            raise Bad('that is a sim::search, which needs no copy: VTR_SEEDS=301-30000 '
                      'tools/check.py test NAME "CASE" runs those seeds')
        at = here.find('for')
        found = LOOP.match(code, start + at) if at >= 0 else None
        if not found:
            raise Bad('no loop `for (T seed = A; seed < B; ++seed)` begins on that line')
        kind, name, first = found.group('type', 'name', 'first')
        kind = ' '.join(kind.split())
        if 'auto' in kind.split():
            kind = 'decltype(%s)' % ' '.join(first.split())
        self.first = int(first.strip().rstrip('uUlL').replace("'", ''), 0) if re.fullmatch(
            r"(0[xX][\da-fA-F']+|[1-9][\d']*|0)[uUlL]*", first.strip()) else None
        # Of one type, as a declaration in a `for` is: the seed, and the one round that is left.
        round_ = ('for (%s %s = static_cast<%s>(::vtr_more_seeds::one()), vtr_round_ = 1; '
                  'vtr_round_ != 0; vtr_round_ = 0)' % (kind, name, kind))
        self.copy = text[:found.start()] + round_ + '\n' * found.group().count('\n') + \
            text[found.end():]
        self.end = code.count('\n', 0, end_of(code, found.end())) + 1
        row, case = max((c for c in cmake_tests.case_names(text) if c[0] <= line),
                        default=(line, None))
        # By the form that clang-format gives: braces do not match where #if has two of one.
        self.case = None if any(r.startswith('}') for r in rows[row - 1:line]) else case


def end_of(code, at):
    """The place of the last character of the statement that begins at `at`."""
    depth = 0
    for i in range(at, len(code)):
        depth += (code[i] in '({[') - (code[i] in ')}]')
        if depth <= 0 and code[i] in ';}':
            return i
    raise Bad('the loop has no end')


def source_target(build_dir, path, target, root):
    """The one program that `path` is a source of, or `target`, which is one of them."""
    import json
    with open(os.path.join(build_dir, 'compile_commands.json'), encoding='utf-8') as f:
        units = json.load(f)
    path = os.path.join(root, path)
    all_ = sorted({m.group(1) for u in units
                   if os.path.normpath(os.path.join(u['directory'], u['file'])) == path
                   for m in [re.search(r'(?:^|/)CMakeFiles/([^/]+)\.dir/', u.get('output', ''))]
                   if m})
    if target and target not in all_:
        raise Bad('%s is not built from it%s' % (target, ', but ' + ', '.join(all_)
                                                 if all_ else ''))
    if not all_:
        raise Bad('nothing on this preset is built from it')
    if len(all_) > 1 and not target:
        raise Bad('it is in %d programs: say --target %s' % (len(all_), '|'.join(all_)))
    return target or all_[0]


def make(program, path, loop, out):
    """Links the program with the loop's copy in the place of the source `path`, in the folder
    `out`: the program."""
    shutil.rmtree(out, ignore_errors=True)  # an old program must not run in its place
    os.makedirs(out)
    units = {o: u for o, u in zip(program.objects, program.sources)
             if os.path.normpath(os.path.join(u['directory'], u['file'])) == path}
    if not units:
        raise Bad('%s is not built from it alone, but through a library' % program.target)
    copy, prelude = os.path.join(out, 'copy.cpp'), os.path.join(out, 'one.hpp')
    with open(prelude, 'w', encoding='utf-8') as f:
        f.write(PRELUDE)
    # Not a `#line` with the source's name: GCC 14 crashes at one before some coroutines (a copy
    # of simulation's contracts_test.cpp, unchanged but for it).
    with open(copy, 'w', encoding='utf-8') as f:
        f.write(loop.copy)
    (old, unit), new = next(iter(units.items())), os.path.join(out, 'copy.o')
    # What the loop's end read may now be read by nobody: no error for a warning.
    run([*program.compile(unit), '-iquote', os.path.dirname(path), '-include', prelude,
         '-Wno-error', '-ffile-prefix-map=%s=%s' % (copy, path), '-c', copy, '-o', new],
        unit['directory'], 'the copy does not compile')
    exe = os.path.join(out, program.target)
    run(program.link(exe, {old: new}), program.dir, 'the copy does not link')
    return exe


def run(command, where, what):
    p = subprocess.run(command, cwd=where, capture_output=True, text=True)
    if p.returncode:
        errors = [l for l in p.stderr.splitlines() if 'error' in l or 'undefined' in l]
        raise Bad('%s:\n    %s' % (what, '\n    '.join(
            l.replace(ROOT + '/', '') for l in (errors or p.stderr.splitlines()[-10:])[:10])))


def played(exe, words, env, limit):
    """Runs the program: (the process, what it printed, whether it had to be ended)."""
    p = subprocess.Popen([exe, *words], cwd=os.path.dirname(exe), env=env, text=True,
                         errors='replace', stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, start_new_session=True)
    try:
        return p, p.communicate(timeout=limit)[0], False
    except subprocess.TimeoutExpired:
        os.killpg(p.pid, signal.SIGKILL)  # its children too: they hold the pipe
        return p, p.communicate()[0], True


def one_seed(exe, words, seed, limit):
    """(whether it passed, whether the loop was reached, the line that says why not)."""
    mark = '%s.%d' % (exe, seed)
    p, out, late = played(exe, words, dict(
        os.environ, VTR_MORE_SEEDS_SEED=str(seed), VTR_MORE_SEEDS_MARK=mark), limit)
    reached = os.path.exists(mark)
    if reached:
        os.unlink(mark)
    if late:
        return False, reached, 'still ran after %g s' % limit
    if p.returncode == 0:
        return True, reached, ''
    rows = [r.strip() for r in out.splitlines() if r.strip()]
    said = next((r for r in rows if re.search(r'check failed|panic|ERROR|runtime error', r)),
                rows[0] if rows else 'no output')
    if p.returncode < 0:
        said = '%s: %s' % (signal.Signals(-p.returncode).name, said)
    return False, reached, said.replace(ROOT + '/', '')[:200]


def after(said, path, loop):
    """Whether the line `said` is a check behind the loop, in its own source."""
    m = re.match(r'(.+?):(\d+): check failed', said)
    return bool(m) and os.path.basename(m.group(1)) == os.path.basename(path) and \
        int(m.group(2)) > loop.end


def report(found, path, loop):
    """Prints what `found`, {seed: one_seed's answer}, says; the exit status."""
    here = '%s:%d' % (path, loop.line)
    missed = [s for s, (_, reached, _) in found.items() if not reached]
    if missed:
        said = found[missed[0]][2]
        print('more_seeds: not looked at: %d of %d processes did not reach the loop of %s%s' % (
            len(missed), len(found), here, '; seed %d: %s' % (missed[0], said) if said else ''))
        return 2
    bad = {s: said for s, (ok, _, said) in found.items() if not ok}
    behind = {s: said for s, said in bad.items() if after(said, path, loop)}
    for s, said in bad.items():
        if s not in behind:
            print('    seed %d: %s' % (s, said))
    if behind:
        first = next(iter(behind))
        print('    behind the loop, where a test may ask for a sum over its seeds: %d seeds, '
              'as %d: %s' % (len(behind), first, behind[first]))
    seeds = '%d of %d seeds (%d to %d)' % (len(bad), len(found), min(found), max(found))
    print('%s more_seeds %s: %s failed%s' % ('[FAIL]' if bad else '[ok]', here, seeds, (
        ': all, so look first at the copy or at what the test needs around it'
        if len(bad) == len(found) > 1 and not behind else '')))
    return 1 if bad else 0


def searched(exe, words, seed, limit):
    """What the program's `sim::search`es say of `seed`: (False, which rule broke), (True, '') or,
    when none of them looked at it, (None, why). Not its exit status: a test may ask afterwards
    for a sum over all its seeds."""
    env = {k: v for k, v in os.environ.items() if k != 'VTR_SEEDS'}
    p, out, late = played(exe, words, dict(env, VTR_SEED=str(seed)), limit)
    broken = re.search(r'^seed %d (breaks the rule .*)$' % seed, out, re.M)
    if broken:
        return False, broken.group(1)
    if late:
        return False, 'still ran after %g s' % limit
    rows = [r.strip() for r in out.splitlines() if r.strip()]
    if 'in the run of seed %d:' % seed in out:
        return False, 'ends the program: %s' % rows[0]
    if 'seed %d keeps every rule' % seed in out:
        return True, ''
    return None, '%s (exit %d)' % (rows[-1] if rows else 'no output', p.returncode)


def registered(target, today, there):
    """The text of a CMakeLists.txt, `there`, with the test as `today`'s registers it: with the
    libraries that it needs now, and also when it is newer than `there`."""
    call = re.compile(r'^[ \t]*vtr_test\(NAME %s\s[^()]*\)' % re.escape(target), re.M)
    now = call.search(today)
    if not now:  # a loop makes its name
        return there
    if call.search(there):
        return call.sub(lambda _: now.group(), there)
    return '%s\n%s\n' % (there, now.group())


def at_revision(target, folder, rev, preset):
    """The program `target` of the commit `rev`, with the files of today's `folder`, its tests, in
    the place of its own. Built as CMake says: a link of our own would leave out what a test
    asks of the libraries (REFUSES_NTH)."""
    import build_at  # Linux only
    out = os.path.join(ROOT, 'build', 'more_seeds', '%s-%s-at' % (preset, target))
    shutil.rmtree(out, ignore_errors=True)  # as in make()
    os.makedirs(out)
    try:
        with build_at.worktree(rev, ROOT) as (sha, tree):
            there = os.path.join(tree, folder)
            os.makedirs(there, exist_ok=True)
            for each in os.scandir(os.path.join(ROOT, folder)):
                if each.is_file():
                    shutil.copy2(each.path, there)
            lists = [os.path.join(root, os.path.dirname(folder), 'CMakeLists.txt')
                     for root in (ROOT, tree)]
            if all(map(os.path.isfile, lists)):
                texts = []
                for path in lists:
                    with open(path, encoding='utf-8') as f:
                        texts.append(f.read())
                with open(lists[1], 'w', encoding='utf-8') as f:
                    f.write(registered(target, *texts))
            build_at.in_worktree(check, sha, preset, [target], out, tree)
    except build_at.Failed as why:
        raise Bad('%s with today\'s %s: %s' % (target, folder, '\n    '.join(
            [why.why, *why.excerpt]))) from why
    return os.path.join(out, target)


def compare(a):
    """--at: the seeds of `a` with the tree's code and with that of a.at; the exit status."""
    build_dir = os.path.join(ROOT, 'build', a.preset)
    if not check.build(a.preset, [a.place]):
        raise Bad('%s does not build' % a.place)
    program = linked.Program(build_dir, a.place)
    unit = program.sources[0]  # the test's own: a library compiled into it comes after
    folder = os.path.relpath(os.path.dirname(os.path.join(unit['directory'], unit['file'])), ROOT)
    exes = {'here': os.path.join(build_dir, program.output),
            'at ' + a.at: at_revision(a.place, folder, a.at, a.preset)}
    broke = dict.fromkeys(exes, 0)
    for seed in a.seed:
        for where, exe in exes.items():
            holds, said = searched(exe, [a.case] if a.case else [], seed, a.timeout)
            if holds is None:
                raise Bad('seed %d %s: no search tried it: %s' % (seed, where, said))
            broke[where] += not holds
            print('    seed %d %s: %s' % (seed, where, said or 'keeps every rule'), flush=True)
    here, there = broke.values()
    print('%s more_seeds %s: %d of %d seeds break a rule here, %d at %s' % (
        '[FAIL]' if there else '[ok]', a.place, here, len(a.seed), there, a.at))
    return 1 if there else 0


def seeds_of(text):
    if not re.fullmatch(r'\d+(,\d+)*', text):
        raise argparse.ArgumentTypeError('not numbers with commas between them: %s' % text)
    return [int(n) for n in text.split(',')]


def positive(text):
    value = int(text)
    if value < 1:
        raise argparse.ArgumentTypeError('not a number above 0: %s' % text)
    return value


def usable(preset):
    """Refuses a preset whose programs cannot be built and run here now."""
    if not preset.startswith('linux-') or preset not in check.preset_names():
        raise Bad('%s is not a preset whose programs run here (linux-*)' % preset)
    why = held.refusal(ROOT)  # it would build a mutant
    if why:
        raise Bad(why)
    if not check.ensure_configured(preset):
        raise Bad('%s cannot be configured' % preset)


def main(argv):
    ap = argparse.ArgumentParser(prog='more_seeds.py', description=__doc__, allow_abbrev=False,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('place', metavar='FILE:LINE|TEST')
    ap.add_argument('--at', metavar='REV', help='compare with this commit, at the seeds of --seed')
    ap.add_argument('--seed', type=seeds_of, metavar='N[,N]', help='the seeds for --at')
    ap.add_argument('--seeds', type=positive, help='how many (300)')
    ap.add_argument('--first', type=int, help="the first seed (the loop's own, else 1)")
    ap.add_argument('-p', '--preset', default='linux-gcc')
    ap.add_argument('--target', help='the program, for a source that several have')
    ap.add_argument('--case', metavar='TEXT', help='run the TEST_CASEs with TEXT in their names, '
                    'for a loop in a function that several call')
    ap.add_argument('-j', '--jobs', type=positive, default=min(4, processors.build_jobs()))
    ap.add_argument('--timeout', type=positive, default=60, help='seconds for one seed (60)')
    a = once.refuse_two(ap).parse_args(argv)
    if bool(a.at) != bool(a.seed):
        ap.error('--at REV and --seed N go together')
    if a.at and (a.seeds or a.first is not None or a.target):
        ap.error('--seeds, --first and --target are for a loop, FILE:LINE, and not for --at')
    a.seeds = a.seeds or 300
    path, _, line = a.place.rpartition(':')
    try:
        if a.at:
            usable(a.preset)
            return compare(a)
        if not path or not line.isdigit():
            raise Bad('say FILE:LINE')
        full = os.path.normpath(os.path.join(ROOT, path))
        path = os.path.relpath(full, ROOT)
        if path.startswith('..') or not os.path.isfile(full):
            raise Bad('no such file in the tree: %s' % path)
        with open(full, encoding='utf-8') as f:
            loop = Loop(f.read(), int(line))
        loop.line = int(line)
        usable(a.preset)
        build_dir = os.path.join(ROOT, 'build', a.preset)
        target = source_target(build_dir, path, a.target, ROOT)
        if not check.build(a.preset, [target]):  # the libraries that it links
            raise Bad('%s does not build' % target)
        exe = make(linked.Program(build_dir, target), full, loop, os.path.join(
            ROOT, 'build', 'more_seeds', '%s-%s' % (a.preset, target)))
    except (Bad, linked.Unknown) as why:
        print('more_seeds: not looked at: %s' % why)
        return 2
    first = a.first if a.first is not None else 1 if loop.first is None else loop.first
    case = a.case or loop.case
    print('more_seeds: seeds %d to %d of %s, each a process of %s%s' % (
        first, first + a.seeds - 1, a.place, target, ' "%s"' % case if case else ''), flush=True)
    words = [case] if case else []
    began = time.monotonic()
    found = {first: one_seed(exe, words, first, a.timeout)}
    likely = (time.monotonic() - began) * (a.seeds - 1) / a.jobs
    if likely > 60 and found[first][1]:
        print('[note] the first took %.1f s, so all may take %d minutes%s' % (
            time.monotonic() - began, likely / 60 + 1, '' if case else
            '; --case TEXT runs only the TEST_CASEs with it in their names'), flush=True)
    with ThreadPoolExecutor(a.jobs) as pool:
        # Nor all of them when the first does not reach the loop: none will.
        seeds = range(first + 1, first + a.seeds) if found[first][1] else ()
        found.update(zip(seeds, pool.map(lambda s: one_seed(exe, words, s, a.timeout), seeds)))
    return report(found, path, loop)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))

#!/usr/bin/env python3
"""What a changed header breaks, by a syntax check alone: nothing is built or linked.

    tools/sweep.py HEADER[,HEADER...] [-p PRESET[,PRESET]] [OPTIONS]
    tools/sweep.py --alone [HEADER,... | --changed [REV] | --all] [OPTIONS]
    OPTIONS: [--names] [--jobs N] [--limit SECONDS]

The first checks every source that includes one of the headers, on each preset, with the command
the preset compiles it by, and prints each distinct error once, with how many sources have it and
one of them, or, with `--names`, all of them. The sources of the header's own component come
first, then one of each other component, so that a run which its limit cuts has seen them all.
HEADER is a path or the name an #include gives it, as for `check.py includers`.

`--alone` compiles public headers (include/vtr/), each as the first and only one of a source: a
program may include any header first, and only this shows what one takes from another. Each is
compiled as a source that may include it is, one of its component's tests if any, on the first
preset configured here that has one. Those in a detail/ directory are left out.
`--changed` takes those that differ from the merge base with REV (main).

It ends with 0 when all were checked and none failed, 1 for an error, 2 when something could not
be checked: the time limit (300 s), a preset that is not configured, a header that the build
writes and has not yet."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check  # noqa: E402
import merge_base  # noqa: E402  the commit a branch left main at
from mutate import compile as compiling  # noqa: E402  a unit's command, for a syntax check
from mutate import contain  # noqa: E402
import reach  # noqa: E402  what includes a header

ROOT = check.ROOT
ERROR = re.compile(r'^(\S+?):(\d+):(?:\d+:)? (?:fatal )?error: (.*)$')
MISSING = re.compile(r"^(\S+): No such file or directory|^'([^']+)' file not found")
REFUSES = re.compile(r'#error|static assertion failed|"')  # GCC's and Clang's words
# Those in detail/ may need what the header that includes them has.
PUBLIC = re.compile(r'(?:libraries|hal|platforms|tools)/(?!.*/detail/).*?\binclude/'
                    r'(vtr/.*\.(?:hpp|h))$')
INCLUDES = re.compile(r'(?:^|\s)(?:-I(\S+)|-isystem (\S+))')
# Where a component's sources are looked for, in this order.
PRESETS = ('linux-gcc', 'linux-clang', 'kvm-x86_64', 'qemu-aarch64', 'qemu-aarch64-kernel',
           'qemu-cortex-m', 'qemu-riscv32', 'windows-clang')
ONE = 300  # seconds for one source


def errors_of(status, out, tracked, root):
    """([(file, line, message)] of a failed check in their order, the missing headers that no file
    of the tree is: the build writes them)."""
    found, generated = {}, set()
    for line in out.splitlines():
        m = ERROR.match(line)
        if not m:
            continue
        gone = MISSING.match(m.group(3))
        name = gone and (gone.group(1) or gone.group(2))
        if name and not any(f.endswith('/' + name) for f in tracked):
            generated.add(name)
        else:
            path = os.path.normpath(m.group(1))
            found[path.removeprefix(root + '/'), m.group(2), m.group(3)] = None
    if status and not found and not generated:
        found['the compiler', str(status), (out.strip().splitlines() or ['no output'])[-1]] = None
    return list(found), generated


def run_all(jobs, at_once, until):
    """[(name, status, output)] of `jobs`, [(name, command, directory)]; those that `until` came
    before have no status."""
    def one(job):
        left = until - time.monotonic()
        if left <= 0:
            return job[0], None, ''
        try:
            p = contain.run(job[1], min(ONE, left), cwd=job[2])
        except subprocess.TimeoutExpired:
            return job[0], None, ''
        return job[0], p.returncode, p.stdout + p.stderr
    with ThreadPoolExecutor(at_once) as pool:
        return list(pool.map(one, jobs))


def tell(what, results, tracked, root, first_only=False, every=False, unchecked=None):
    """Prints what `results` say; the exit status. `first_only`: of each its first error, and
    none for a header that itself says it cannot be used so (`#error`, a static_assert).
    `every`: with an error, all that have it. `unchecked`, a list, gets what was not checked."""
    by, generated, late = {}, {}, 0
    for name, status, out in results:
        late += status is None
        if status is None and unchecked is not None:
            unchecked.append(name)
        errors, missing = errors_of(status, out, tracked, root) if status else ([], ())
        if first_only and errors:
            errors = [] if errors[0][0] == name and REFUSES.match(errors[0][2]) else errors[:1]
        for e in errors:
            by.setdefault(e, []).append(name)
        for m in missing:
            generated.setdefault(m, []).append(name)
        if missing and unchecked is not None:
            unchecked.append(name)
    for (path, line, message), names in sorted(by.items(), key=lambda x: (-len(x[1]), x[0])):
        print('%s:%s: %s (%d%s)' % (path, line, message[:200], len(names),
                                    '' if every else ': ' + names[0]))
        for name in names if every else ():
            print('    ' + name)
    for header, names in sorted(generated.items()):
        print('[INCOMPLETE] %d not checked, for %s is not written yet: %s' % (
            len(names), header, names[0]))
    if late:
        print('[INCOMPLETE] %d not checked: the time was over (--limit)' % late)
    bad = len({n for names in by.values() for n in names})
    skipped = late + len({n for names in generated.values() for n in names})
    print('[%s] sweep %s: %d checked, %d with an error, %d distinct%s' % (
        'FAIL' if by else 'INCOMPLETE' if skipped else 'ok', what, len(results) - skipped, bad,
        len(by), ', %d not checked' % skipped if skipped else ''), flush=True)
    return 1 if by else 2 if skipped else 0


def syntax(unit):
    return [w for w in compiling.syntax_command(unit) if w != '-c'] + ['-fsyntax-only']


def units_of(root, preset):
    """[(source from the root, its entry)] of the preset's compile database."""
    try:
        with open(os.path.join(root, 'build', preset, 'compile_commands.json')) as f:
            return [(os.path.relpath(os.path.join(u['directory'], u['file']), root), u)
                    for u in json.load(f)]
    except (OSError, ValueError):
        return []


def in_order(sources, first):
    """The sources of the components `first`, then one of each other component, then the rest: a
    run that its limit cuts has then seen every component."""
    seen, own, one, rest = set(), [], [], []
    for source in sorted(sources):
        where = reach.component(source)
        (own if where in first else rest if where in seen else one).append(source)
        seen.add(where)
    return own + one + rest


def includers(names, preset, at_once, until, root=ROOT, every=False):
    """The first form on one preset; its status."""
    found = reach.opened(check, preset, names)
    if found is None:
        return 2
    graph, headers = found
    reached = graph.of(headers)
    gaps = reach.all_gaps(check, graph, reached)
    chosen = {}
    for source, unit in units_of(root, preset):
        if source in reached:
            chosen.setdefault(source, unit)  # one of its targets' commands
    order = in_order(chosen, {reach.component(h) for h in headers})
    status = tell('%s, %s' % (preset, reach.some(headers, 3)), run_all(
        [(s, syntax(chosen[s]), chosen[s]['directory']) for s in order], at_once, until),
        graph.tracked, root, every=every)
    reach.tell(gaps)
    return status


def directory(header):
    """The include directory of a public header."""
    return header[:-len(PUBLIC.match(header).group(1)) - 1]


def alone(headers, at_once, until, root=ROOT, presets=PRESETS, every=False, unchecked=None):
    """The second form for `headers`, paths from the root; its status. `unchecked`, a list, gets
    the headers that could not be checked."""
    jobs, left, tracked = [], sorted(headers), tracked_files(root)
    # After its own: that source may not use all that the header does (check-deps judges DEPS).
    others = ['-I' + os.path.join(root, d) for d in sorted(
        {directory(f) for f in tracked if PUBLIC.match(f)}) if not d.startswith('platforms/')]
    with tempfile.TemporaryDirectory() as d:
        for preset in presets:
            if not left:
                break
            theirs = {}  # {include directory: the sources compiled with it}
            for source, unit in units_of(root, preset):
                if source.endswith(compiling.CXX_SUFFIXES[:3]):
                    for d1, d2 in INCLUDES.findall(unit.get('command', '')):
                        theirs.setdefault(os.path.relpath(d1 or d2, root), []).append(
                            (source, unit))
            still = []
            for h in left:
                units = theirs.get(directory(h))
                if not units:
                    still.append(h)
                    continue
                # Its component's, and a test's: that has the testing headers' directories too.
                mine = reach.component(h)
                unit = min(units, key=lambda u: (reach.component(u[0]) != mine,
                                                 '/tests/' not in u[0], u[0]))[1]
                one = os.path.join(d, '%d.cpp' % len(jobs))
                with open(one, 'w', encoding='utf-8') as f:
                    f.write('#include <%s>\n' % PUBLIC.match(h).group(1))
                at = os.path.normpath(os.path.join(unit['directory'], unit['file']))
                jobs.append((h, [one if os.path.normpath(os.path.join(unit['directory'], w)) == at
                                 else w for w in syntax(unit)] + others, unit['directory']))
            left = still
        status = tell('--alone', run_all(jobs, at_once, until), tracked, root, True, every,
                      unchecked)
    if unchecked is not None:
        unchecked += left
    if left:
        print('[INCOMPLETE] no preset configured here compiles a source with the directory of '
              '%d: %s' % (len(left), reach.some(left, 3)))
    return status or (2 if left else 0)


def tracked_files(root):
    p = subprocess.run(['git', 'ls-files', '-co', '--exclude-standard', '-z'], cwd=root,
                       capture_output=True, text=True, check=True)
    return {f for f in p.stdout.split('\0') if f}


def public_headers(root, changed_since=None):
    """The public headers of the tree, or those that differ from a commit."""
    files = tracked_files(root)
    if changed_since:
        p = subprocess.run(['git', 'diff', '--name-only', '-z', changed_since], cwd=root,
                           capture_output=True, text=True, check=True)
        new = subprocess.run(['git', 'ls-files', '-o', '--exclude-standard', '-z'], cwd=root,
                             capture_output=True, text=True, check=True)
        files &= set((p.stdout + new.stdout).split('\0'))
    return sorted(f for f in files if PUBLIC.match(f) and os.path.isfile(os.path.join(root, f)))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    ap.add_argument('headers', nargs='?', default='')
    ap.add_argument('-p', '--preset', default='linux-clang')
    ap.add_argument('--alone', action='store_true')
    ap.add_argument('--changed', nargs='?', const='main', metavar='REV')
    ap.add_argument('--all', action='store_true')
    ap.add_argument('--names', action='store_true')
    ap.add_argument('--jobs', type=int, default=4)
    ap.add_argument('--limit', type=float, default=300)
    a = ap.parse_args(argv)
    names = reach.words(a.headers)
    if (a.changed or a.all) and not a.alone or bool(names) + bool(a.changed) + a.all != 1:
        ap.error('give HEADERs, or --alone with one of HEADERs, --changed and --all')
    until = time.monotonic() + a.limit
    if not a.alone:
        statuses = [includers(names, p, a.jobs, until, every=a.names)
                    for p in check.presets_named(a.preset)]
        return next((s for s in (1, 2) if s in statuses), 0)
    if names:
        tracked = tracked_files(ROOT)
        try:
            headers = [reach.header_of(ROOT, tracked, n) for n in names]
        except ValueError as e:
            ap.error(str(e))
        private = [h for h in headers if not PUBLIC.match(h)]
        if private:
            ap.error('no public header: ' + ', '.join(private))
    else:
        base = a.changed and (merge_base.with_main(ROOT)[0] if a.changed == 'main' else
                              merge_base.git(ROOT, 'merge-base', a.changed, 'HEAD')
                              .stdout.strip())
        if a.changed and not base:
            ap.error('--changed: no merge base with %s' % a.changed)
        headers = public_headers(ROOT, base)
    if not headers:
        print('[ok] sweep --alone: no public header changed')
        return 0
    return alone(headers, a.jobs, until, every=a.names)


if __name__ == '__main__':
    sys.exit(main())

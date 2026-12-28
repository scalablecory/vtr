#!/usr/bin/env python3
"""What a change of a component does to the others: `check.py gate`'s step `users`.

    tools/header_users.py COMPONENT[,COMPONENT...] [--limit SECONDS] [--jobs N]

When public headers of the component changed since main, those that main has too, it says
- which `vtr` headers these newly include, themselves or through others, and which namespaces of
  `vtr` that brings. A program that says `using namespace vtr;` then has these names beside its
  own: net-linux's header once brought `vtr::secrets` into every network program so, and its own
  gate passed (N170);
- what no longer compiles: the sources of the other components that include them, by a syntax
  check on linux-gcc, which builds and runs nothing. First those that a new namespace can harm (they
  use its name and `using namespace` of the one it is in), then one of each component, then the
  rest, until the limit is over (LIMIT). What was not checked is counted, with the command for all.

And it names the tests of programs that the component is in, on every preset that has them, which
no gate of it runs (C67); tools/component_users.py chooses them.

It misses: what fails only when it runs or is linked; a source that linux-gcc does not compile
(another system's, an image's), which `[INCOMPLETE]` counts; a new name that is no namespace; and,
of a header that most of the tree includes, the sources that the limit cuts. Of `core` 186 of 2036
sources took 100 s with 3 jobs beside others, so all of them take 18 minutes, the time for the whole
end of a batch; 51 of `net-linux` took 44 s and 15 of `parse` 6 s. With 32 jobs 1048 of the 1855
that include `core`'s panic.hpp took 120 s (2026-12-28). A source whose `using namespace` comes from
a header is not known as one that a new namespace can harm: it waits for its ordinary turn.

It ends with 0, 1 for a source that does not compile, 2 when nothing could be told."""
import argparse
import math
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check  # noqa: E402
import component_users  # noqa: E402  the tests of programs that a component is in
import gate  # noqa: E402  (check.py imports it) the directories, what changed
import merge_base  # noqa: E402  the commit a branch left main at
import processors  # noqa: E402  how many jobs
import reach  # noqa: E402  what includes a header
import sweep  # noqa: E402  the syntax check

ROOT = check.ROOT
PRESET = 'linux-gcc'
LIMIT = 120  # seconds for the sources of others; http's 237 nearly fit
SECOND_JOBS = 2.5  # seconds of one job that a source takes: 1.6 to 2.6 were measured
TESTS = 15  # seconds to find the tests that are named, mostly for the CMake files of 7 presets
NAMED = 4  # tests of a preset by name

INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"]([^>"]+)[>"]', re.M)
OPENED = re.compile(r'^[ \t]*(?:inline[ \t]+)?namespace[ \t]+(vtr(?:::\w+)+)[ \t]*\{', re.M)
USED = re.compile(r'^[ \t]*using[ \t]+namespace[ \t]+(?:::)?(vtr[\w:]*)[ \t]*;', re.M)
PRIVATE = re.compile(r'::(?:detail|testing)\b')


def read(root, path):
    try:
        with open(os.path.join(root, path), encoding='utf-8', errors='replace') as f:
            return f.read()
    except OSError:
        return ''


def code(text):
    """The text without its blank lines and those of comments."""
    return [line for line in map(str.strip, text.splitlines())
            if line and not line.startswith('//')]


class Tree:
    """The public headers of the working tree, or of the commit `rev`, with what they include."""

    def __init__(self, root, rev=None, changed=()):
        self.root, self.rev, self.changed, self.texts = root, rev, set(changed), {}
        listed = ['ls-tree', '-r', '-z', '--name-only', rev] if rev else [
            'ls-files', '-co', '--exclude-standard', '-z']
        self.named = {}  # {the name an #include gives it: the files}
        for f in merge_base.git(root, *listed).stdout.split('\0'):
            name = re.search(r'(?:^|/)include/(vtr/.+)$', f)
            if name:
                self.named.setdefault(name.group(1), []).append(f)

    def has(self, path):
        return any(path in files for files in self.named.values())

    def text(self, path):
        """Of a file that did not change since `rev` the working tree has the text."""
        if path not in self.texts:
            self.texts[path] = merge_base.git(
                self.root, 'show', '%s:%s' % (self.rev, path)).stdout \
                if self.rev and path in self.changed else read(self.root, path)
        return self.texts[path]

    def included(self, path):
        """The public headers in `path`, itself among them, whatever an #if says."""
        seen, todo = {path}, [path]
        while todo:
            f = todo.pop()
            beside = os.path.dirname(f)
            for name in INCLUDE.findall(self.text(f)):
                here = os.path.normpath(os.path.join(beside, name))
                name = here.partition('/include/')[2] if not name.startswith('vtr/') else name
                for g in self.named.get(name, ()):
                    if g not in seen:
                        seen.add(g)
                        todo.append(g)
        return seen

    def namespaces(self, files):
        """The namespaces below `vtr` that `files` open and a program may name."""
        out = set()
        for f in files:
            for full in OPENED.findall(self.text(f)):
                if not PRIVATE.search(full):
                    words = full.split('::')
                    out.update('::'.join(words[:n]) for n in range(2, len(words) + 1))
        return out


def of(directories, changed, root=ROOT):
    """The changed headers under the `include/` of `directories` whose code differs from main's:
    those that a source of main may include."""
    base = merge_base.with_main(root)[0]
    if not base:
        return []
    old = Tree(root, base, changed or ())
    return sorted(f for f in changed or () if f.endswith(('.hpp', '.h')) and any(
        f.startswith(d + '/include/') for d in directories) and old.has(f) and
        os.path.isfile(os.path.join(root, f)) and code(old.text(f)) != code(read(root, f)))


def brought(headers, changed, root=ROOT):
    """{(headers newly included, namespaces newly there): the `headers` that bring them}."""
    now, old = Tree(root), Tree(root, merge_base.with_main(root)[0], changed or ())
    out = {}
    for h in headers:
        new, was = now.included(h), old.included(h)
        files = tuple(sorted(f.partition('include/')[2] for f in new - was))
        names = tuple(sorted(now.namespaces(new) - old.namespaces(was)))
        if files or names:
            out.setdefault((files, names), []).append(h)
    return out


def in_danger(text, names):
    """Whether a program with this `text` has one of the namespaces `names` beside its own names
    now, and uses that name."""
    using = set(USED.findall(text))
    return any(n.rpartition('::')[0] in using and
               re.search(r'\b%s\b' % n.rpartition('::')[2], text) for n in names)


def users(headers, directories, root=ROOT):
    """([(source, its entry of the compile database)] of the sources of others that include one of
    `headers`, what is not known), or None when the preset is not configured."""
    found = reach.opened(check, PRESET, headers)
    if found is None:
        return None
    graph, paths = found
    reached, out = graph.of(paths), {}
    own = tuple(d + '/' for d in directories)
    for source, unit in sweep.units_of(root, PRESET):
        if source in reached and not source.startswith(own):
            out.setdefault(source, unit)
    return list(out.items()), reach.all_gaps(check, graph, reached)


def takes(directories, changed, root=ROOT):
    """(at least, likely, at most) seconds of the gate's step, by how many sources it has. An
    unconfigured preset has all that the limit lets."""
    headers = of(directories, changed, root)
    if not headers:
        return TESTS / 2, TESTS, TESTS * 2
    built = os.path.isfile(os.path.join(root, 'build', PRESET, 'build.ninja'))
    count = len(users(headers, directories, root)[0]) if built else math.inf
    likely = min(LIMIT, count * SECOND_JOBS / processors.build_jobs())
    return TESTS / 2 + likely / 2, TESTS + likely, TESTS * 2 + min(LIMIT, likely * 2)


def first_error(out):
    """The first error of a compiler's output: the others of a source mostly follow from it, and
    would push it out of what a gate shows."""
    return next((line for line in out.splitlines() if sweep.ERROR.match(line)), out)


def compiled(headers, directories, names, jobs, limit, root=ROOT):
    """Checks the users of `headers`, those that the new namespaces `names` can harm first;
    the exit status."""
    found = users(headers, directories, root)
    if found is None:
        return 2
    units, gaps = dict(found[0]), found[1]
    if not units:
        print('[note] users: no source of another component on %s includes %s' % (
            PRESET, reach.some(headers, 3)))
        return 0
    harmed = sorted(s for s in units if names and in_danger(read(root, s), names))
    order = harmed + sweep.in_order(set(units) - set(harmed), ())
    late = []
    results = sweep.run_all([(s, sweep.syntax(units[s]), units[s]['directory']) for s in order],
                            jobs, time.monotonic() + limit)
    status = sweep.tell('of users on %s' % PRESET, [
        (s, st, first_error(out)) for s, st, out in results],
        sweep.tracked_files(root), root, unchecked=late)
    if names:
        print('[note] users: of these sources %d say `using namespace` and use a new name%s' % (
            len(harmed), '; they were compiled first' if harmed else ''))
    if late:
        print('[note] users: %d of %d sources that include %s were NOT compiled, for %d s are over '
              'or a header is not written yet; all of them: tools/sweep.py %s -p %s --limit '
              '1800' % (len(late), len(order), reach.some(headers, 2), limit, ','.join(headers),
                        PRESET))
    reach.tell(gaps)
    return 1 if status == 1 else 0


def tell_brought(found):
    """Says what `brought` found; the new namespaces."""
    every = set()
    for (files, names), headers in sorted(found.items()):
        every.update(names)
        print('[note] users: %s newly %s%s' % (
            reach.some(headers, 2), ' and '.join(
                ['brings namespace ' + ', '.join(names)] * bool(names) +
                ['includes ' + reach.some(files, 4)] * bool(files)),
            ': a program that says `using namespace %s;` has that name now' %
            names[0].rpartition('::')[0] if names else ''))
    return every


def tell_tests(name, directory, root=ROOT):
    """Names the tests of programs that the component is in, which its gate does not run."""
    found, unknown = component_users.of(name, directory, root)
    for preset, why in unknown:
        print('[note] users: which tests of %s have %s is not known: %s' % (preset, name, why))
    for preset, tests, count in found:
        print('[note] users: not run, on %s: %s' % (preset, reach.some(tests, NAMED) + (
            '' if count == len(tests) else ' (one of each program; %d have %s)' % (count, name))))
    print('[note] users: not run, the tests of other libraries that use %s: tools/check.py test '
          '--dependents %s -p %s%s' % (
              name, name, 'windows-clang' if directory.startswith('hal/windows/') else PRESET,
              '; the commands of those above: tools/check.py list --users ' + name
              if found else ''))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    ap.add_argument('components', metavar='COMPONENT[,COMPONENT...]')
    ap.add_argument('--limit', type=float, default=LIMIT)
    ap.add_argument('--jobs', type=int, default=processors.build_jobs())
    a = ap.parse_args(argv)
    dirs = gate.gated_dirs([n for n in a.components.split(',') if n])
    if not dirs or None in dirs.values():
        ap.error('no component %s' % ', '.join(n for n, d in dirs.items() if not d))
    changed = gate.changed_since_main()
    if changed is None:
        print('[FAIL] users: git cannot tell what changed since main')
        return 2
    headers, status = of(dirs.values(), changed), 0
    if headers:
        names = tell_brought(brought(headers, changed))
        status = compiled(headers, dirs.values(), names, a.jobs, a.limit)
    else:
        print('[note] users: no public header that main has changed, so no source was compiled')
    for name, directory in dirs.items() if not status else ():  # else what failed is said last
        tell_tests(name, directory)
    return status


if __name__ == '__main__':
    sys.exit(main())

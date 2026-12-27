"""What a header change reaches, before a build: `check.py includers`, `affected-tests` and
`build --includers`.

Two graphs are joined. Which file includes which is read from the sources (mutate/includes.py,
0.2 s for the tree), because ninja knows the headers of a unit only once it was built (300 of
the 1,300 in a tree where a worker builds what it needs). What is made of what is read from
build.ninja, with the headers ninja recorded for the units that are built. A name included
through a macro is the header that the unit's definitions give it.

An `#if` is not read, so the answer can hold a unit too many. Where it can hold one too few
it says so on a line `[INCOMPLETE]`, and its count reads "at least": sources that include the
header and that the preset does not compile, a generated header that is not written yet, a
test that names no target, a build.ninja older than a CMake file, a preset that is not
configured."""
import json
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import preset_reach  # noqa: E402  the same over every preset, without a build tree
from mutate import includes  # noqa: E402

EDGE = re.compile(r'^build (.*?)(?<!\$): (\S+)(.*)$')
COMPILES = re.compile(r'^build \S+: \w+_COMPILER__\S+ (\S+)', re.M)
PATH = re.compile(r'(?:\$.|[^\s$|:])+')
# A definition that names a header, for `#include NAME`.
NAMED = re.compile(r'-D(\w+)=\\?["<]([^\s"\\>]+\.(?:hpp|h|inc|ipp))\\?[">]')
UNDER = re.compile(r'(?:-I|-isystem )(\S+)')
OBJECT = re.compile(r'CMakeFiles/([^/]+)\.dir/')
# Our own headers by their names: one of these that is found nowhere is a gap to tell.
OURS = ('.hpp', '.ipp', '.inc')


def some(names, most=6):
    names = list(names)
    return ', '.join(names[:most]) + (' and %d more' % (len(names) - most)
                                      if len(names) > most else '')


class Reach:
    """The files and outputs of `preset` in the tree at `root`, and what each one is in.
    Paths are from the root, an output's too."""

    def __init__(self, root, preset):
        self.root, self.preset = root, preset
        self.build = os.path.join(root, 'build', preset)
        with open(os.path.join(self.build, 'build.ninja'), errors='replace') as f:
            lines = f.read().split('\n')
        files = subprocess.run(['git', 'ls-files', '-co', '--exclude-standard', '-z'], cwd=root,
                               capture_output=True, text=True, check=True).stdout
        self.tracked = set(files.split('\0')) - {''}
        self.into, self.compiled, self.phony = {}, {}, set()
        self.dirs, self.macros = set(), {}
        self.read_edges(lines)
        self.missing = {}  # a generated header not written yet: the files that include it
        self.read_includes()
        self.read_recorded()

    def path(self, name):
        """A path of build.ninja, from the root."""
        name = re.sub(r'\$(.)', r'\1', name)
        return os.path.relpath(os.path.normpath(os.path.join(self.build, name)), self.root)

    def add(self, source, output):
        self.into.setdefault(source, set()).add(output)

    def read_edges(self, lines):
        source = None
        for line in lines:
            m = EDGE.match(line)
            if m:
                source = None
                # After `||`: what must exist before, not what the output is made of.
                inputs = PATH.findall(m.group(3).split('||')[0].replace('|', ' '))
                outputs = [self.path(p) for p in PATH.findall(m.group(1).split(' | ')[0])]
                if m.group(2) == 'phony':
                    self.phony.update(outputs)
                for i in map(self.path, inputs):
                    for o in outputs:
                        self.add(i, o)
                if '_COMPILER__' in m.group(2) and inputs:
                    source = self.path(inputs[0])
                    self.compiled.setdefault(source, set()).update(outputs)
            elif source and line.startswith('  DEFINES = '):
                for name, header in NAMED.findall(line):
                    self.macros.setdefault(name, set()).add((source, header))
            elif source and line.startswith('  INCLUDES = '):
                self.dirs.update(d for d in map(self.path, UNDER.findall(line))
                                 if d.startswith('build/'))

    def read_includes(self):
        """The include graph, generated headers in it. A macro's header counts for every
        file that includes by that macro."""
        inc = includes.Includes(self.root, self.tracked)
        todo = sorted(f for f in self.tracked | set(self.compiled)
                      if f.endswith(includes.SOURCES + includes.HEADERS))
        seen = set(todo)

        def generated(name, f):
            """The generated files that `name`, included by `f`, may be."""
            beside = os.path.normpath(os.path.join(os.path.dirname(f), name))
            at = [os.path.join(d, name) for d in sorted(self.dirs)] + [beside]
            written = [p for p in at if p.startswith('build/')
                       and os.path.isfile(os.path.join(self.root, p))]
            return written or [p for p in at if p in self.outputs()]
        while todo:
            f = todo.pop()
            found = list(inc.included(f))
            for name in inc.unknown.get(f, ()):
                hits = generated(name, f)
                if not hits and name.endswith(OURS):
                    self.missing.setdefault(name, set()).add(f)
                found += hits
            if f in inc.by_macro:
                for macro in inc.by_macro[f]:
                    for source, name in self.macros.get(macro, ()):
                        at = self.path(name) if os.path.isabs(name) else os.path.normpath(
                            os.path.join(os.path.dirname(source), name))
                        found += [at] if at in self.tracked or at.startswith('build/') else \
                            inc.named(name)
            for g in found:
                self.add(g, f)
                if g not in seen:
                    seen.add(g)
                    todo.append(g)
                    if g.startswith('build/') and not os.path.isfile(os.path.join(self.root, g)):
                        self.missing.setdefault(g, set()).add(f)

    def outputs(self):
        if not hasattr(self, '_outputs'):
            self._outputs = set().union(*self.into.values()) - self.phony
        return self._outputs

    def read_recorded(self):
        """The headers ninja recorded for what is built."""
        p = subprocess.run(['ninja', '-C', self.build, '-t', 'deps'], capture_output=True,
                           text=True)
        output, self.recorded = None, 0
        for line in p.stdout.splitlines():
            if ': #deps' in line:
                output = self.path(line.split(':')[0])
                self.recorded += 1
            elif output and line.startswith('    '):
                self.add(self.path(line.strip()), output)

    def of(self, headers):
        """Every file and output that one of `headers` is in, themselves included."""
        seen, todo = set(headers), list(headers)
        while todo:
            for f in self.into.get(todo.pop(), ()):
                if f not in seen:
                    seen.add(f)
                    todo.append(f)
        return seen

    def units(self, reached):
        """{source: its objects} of the reached sources that the preset compiles."""
        return {s: sorted(o) for s, o in self.compiled.items() if s in reached}

    def gaps(self, reached, judged=()):
        """Why the answer may lack something, a line each. `judged`: sources that a test
        compiles when it runs."""
        out = []
        if self.path('build.ninja') in reached:
            out.append('CMake reads it when %s is configured, and what it makes of it is not '
                       'known' % self.preset)
        for name, users in sorted(self.missing.items()):
            if self.of(users) & set(self.compiled):
                out.append('%s is generated and not written yet, so what it includes is not '
                           'known: %s' % (name, some(sorted(users), 3)))
        elsewhere = sorted(f for f in reached if f.endswith(includes.SOURCES)
                           and f in self.tracked and f not in self.compiled
                           and f not in judged)
        if elsewhere:
            out.append('%s does not compile %d source(s) that include it: %s' % (
                self.preset, len(elsewhere), self.presets_of(elsewhere)))
        return out

    def presets_of(self, sources):
        """Which other configured presets compile them, and what none does."""
        left, counts, there = set(sources), [], os.path.join(self.root, 'build')
        for preset in sorted(os.listdir(there)):
            path = os.path.join(there, preset, 'build.ninja')
            if preset == self.preset or not os.path.isfile(path):
                continue
            with open(path, errors='replace') as f:
                compiled = {os.path.relpath(s, self.root) for s in COMPILES.findall(f.read())}
            if compiled & set(sources):
                counts.append('%s %d' % (preset, len(compiled & set(sources))))
                left -= compiled
        said = 'of them, ' + ', '.join(counts) if counts else 'no configured preset does'
        if counts and left:
            said += '; no configured preset compiles %s' % some(sorted(left), 3)
        return said + ('' if counts else ' (%s)' % some(sources, 3))


def header_of(root, tracked, name):
    """The tracked file `name` is: a path, or the name an #include gives it."""
    at = os.path.relpath(os.path.abspath(name), root)
    if at in tracked:
        return at
    if name in tracked:
        return name
    hits = sorted(f for f in tracked if f.endswith('/' + name))
    if len(hits) == 1:
        return hits[0]
    raise ValueError('%s: %s' % (name, 'more than one file: ' + some(hits) if hits else
                                 'no tracked file (a generated header has none: name what '
                                 'it is made from)'))


def component(path):
    parts = path.split('/')
    return '/'.join(parts[:3 if parts[0] == 'libraries' else 2])


def reached_tests(reach, reached, tests, targets_of):
    """([test reached], [test that names no target], [test of a script that needs no build])
    of ctest's `tests`; `targets_of(test)` gives (command, targets or None)."""
    names = {n for f in reached if f.startswith('build/') for n in (f, os.path.basename(f))}
    hit, unknown, scripts = [], [], []
    for t in tests:
        command, targets = targets_of(t)
        files = {os.path.relpath(a, reach.root) for a in command if os.path.isabs(a)}
        if files & reached or (targets and targets & names):
            hit.append(t['name'])
        elif targets is None:
            unknown.append(t['name'])
        elif not targets and not any(f.endswith(includes.SOURCES) for f in files):
            scripts.append(t['name'])
    return hit, unknown, scripts


def opened(check, preset, names):
    """(the Reach of `preset`, the headers) for the command line's HEADERs, or None after
    saying why not."""
    if not os.path.isfile(os.path.join(check.ROOT, 'build', preset, 'build.ninja')):
        print('[INCOMPLETE] %s is not configured here, so nothing is known of it: cmake '
              '--preset %s' % (preset, preset), file=sys.stderr)
        return None
    reach = Reach(check.ROOT, preset)
    try:
        return reach, [header_of(check.ROOT, reach.tracked, n) for n in names]
    except ValueError as e:
        print('[FAIL] %s' % e, file=sys.stderr)
        return None


def all_gaps(check, reach, reached, judged=()):
    gaps = reach.gaps(reached, judged)
    if check.planned_steps(reach.build, {'build.ninja'}):
        gaps.append('a CMake file changed since %s was configured: check.py build -p %s '
                    'build.ninja' % (reach.preset, reach.preset))
    return gaps


def tell(gaps):
    sys.stdout.flush()
    for gap in gaps:
        print('[INCOMPLETE] ' + gap, file=sys.stderr)


def words(arg):
    return [w for w in arg.split(',') if w]


def cmd_includers(args, check):
    """`check.py includers HEADER[,HEADER] [-p PRESET[,PRESET]]`: the units that include one
    of the headers, by component with their targets."""
    status = 0
    for preset in words(args.preset):
        found = opened(check, preset, words(args.header))
        if found is None:
            status = check.DID_NOT_RUN
            continue
        reach, headers = found
        reached = reach.of(headers)
        units, gaps = reach.units(reached), all_gaps(check, reach, reached)
        objects = sorted(o for found in units.values() for o in found)
        by = {}
        for o in objects:
            m = OBJECT.search(o)
            by.setdefault(None if not m else m.group(1), []).append(o)
        print('includers: %s%d of %d sources of %s include %s: %d objects in %d targets, %s '
              'step(s) to build them now' % (
                  'at least ' if gaps else '', len(units), len(reach.compiled), preset,
                  some(headers, 3), len(objects), len(by),
                  check.planned_steps(reach.build, {os.path.relpath(
                      os.path.join(check.ROOT, o), reach.build) for o in objects})))
        rows = {}
        for source, made in units.items():
            row = rows.setdefault(component(source), (set(), set()))
            row[0].add(source)
            row[1].update(m.group(1) for m in map(OBJECT.search, made) if m)
        for name, (sources, targets) in sorted(rows.items()):
            print('  %s %d: %s' % (name, len(sources), some(sorted(targets))))
        tell(gaps)
    return status


def judged_tests(check, reach, reached):
    """([test built from one of `reached`], [script that needs no build, not judged], how many
    tests the preset has, the gaps), or None after saying that ctest lists none."""
    p = subprocess.run(['ctest', '--test-dir', reach.build, '--show-only=json-v1'],
                       capture_output=True, text=True)
    if p.returncode:
        print('[FAIL] ctest lists no test of %s: %s' % (reach.preset, p.stderr.strip()[:200]),
              file=sys.stderr)
        return None
    tests = json.loads(p.stdout).get('tests', [])
    commands = check.ctest_file_commands(reach.build)

    def targets_of(t):
        props = {q['name']: q.get('value') for q in t.get('properties', [])}
        command = t.get('command') or commands.get(t['name'], [])
        return command, check.test_build_targets(command, props, reach.build)
    hit, unknown, scripts = reached_tests(reach, reached, tests, targets_of)
    gaps = all_gaps(check, reach, reached, {
        os.path.relpath(a, reach.root) for t in tests for a in t.get('command', [])
        if a.endswith(includes.SOURCES) and os.path.isabs(a)})
    if unknown:
        gaps.append('%d test(s) name no target, so whether they reach it is not known: %s'
                    % (len(unknown), some(unknown)))
    return hit, scripts, len(tests), gaps


def users_tests(check, preset, dirs):
    """`check.py test --dependents`: the tests of a configured preset that are built from what the
    components in `dirs` offer others, the files of their include/ and src/, their own tests
    among them; None after saying why not."""
    reach = Reach(check.ROOT, preset)
    offered = tuple('%s/%s/' % (d, part) for d in dirs for part in ('include', 'src'))
    judged = judged_tests(check, reach, reach.of(
        {f for f in reach.tracked if f.startswith(offered)}))
    if judged is None:
        return None
    tell(judged[3])
    return judged[0]


def every_preset(args, check):
    """`check.py affected-tests HEADER -p all [--names]`: a line for each preset that has a test
    built from it, with the tests that no preset before it has."""
    files = subprocess.run(['git', 'ls-files', '-co', '--exclude-standard', '-z'],
                           cwd=check.ROOT, capture_output=True, text=True, check=True).stdout
    tracked = set(files.split('\0')) - {''}
    try:
        headers = [header_of(check.ROOT, tracked, n) for n in words(args.header)]
    except ValueError as e:
        print('[FAIL] %s' % e, file=sys.stderr)
        return check.DID_NOT_RUN
    presets = check.preset_names()
    found, unknown = preset_reach.of(headers, presets, check.ROOT, tracked)
    seen, having = set(), [p for p in presets if found.get(p)]
    print('affected-tests: %d of %d presets have a test built from %s%s' % (
        len(having), len(presets), some(headers, 3), ':' if having else ''))
    for preset in having:
        new = [t for t in found[preset] if t not in seen]
        seen.update(new)
        shown = new if args.names else new[:12]
        print('  %s: %d%s%s%s' % (
            preset, len(found[preset]),
            ', %d of them on no preset above' % len(new) if len(new) != len(found[preset]) else '',
            ': ' + ','.join(shown) if new else '',
            ' and %d more (--names)' % (len(new) - len(shown)) if new[len(shown):] else ''))
    tell(['which tests %s has is not known: %s' % one for one in unknown.items()])
    return check.DID_NOT_RUN if unknown else 0


def cmd_affected_tests(args, check):
    """`check.py affected-tests HEADER[,HEADER] [-p PRESET[,PRESET]] [--names]`: the ctest
    tests that are built from one of the headers, or compile it when they run. `-p all`: those of
    every preset, read from the sources and the CMake files."""
    if args.preset == 'all':
        return every_preset(args, check)
    status = 0
    for preset in words(args.preset):
        found = opened(check, preset, words(args.header))
        if found is None:
            status = check.DID_NOT_RUN
            continue
        reach, headers = found
        judged = judged_tests(check, reach, reach.of(headers))
        if judged is None:
            status = check.DID_NOT_RUN
            continue
        hit, scripts, count, gaps = judged
        if args.names:
            print(','.join(hit))
        else:
            print('affected-tests: %s%d of %d tests of %s are built from %s%s' % (
                'at least ' if gaps else '', len(hit), count, preset, some(headers, 3),
                ':' if hit else ''))
            for t in hit:
                print('  ' + t)
            if scripts:
                print('[note] not judged, scripts that need no build: ' + some(scripts))
        tell(gaps)
    return status


def includer_objects(check, preset, names):
    """The objects of the units that include one of the headers `names`, as ninja names
    them, after saying how many and what the list may lack; None after saying why not."""
    found = opened(check, preset, words(names))
    if found is None:
        return None
    reach, headers = found
    reached = reach.of(headers)
    gaps = all_gaps(check, reach, reached)
    objects = sorted(os.path.relpath(os.path.join(check.ROOT, o), reach.build)
                     for made in reach.units(reached).values() for o in made)
    print('[note] --includers: %s%d objects of %s include %s' % (
        'at least ' if gaps else '', len(objects), preset, some(headers, 3)), flush=True)
    tell(gaps)
    return objects

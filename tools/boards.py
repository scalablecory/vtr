#!/usr/bin/env python3
"""Board support pages (phase 12n): for each board, every component it uses and how far its
support has come, computed from evidence.

  tools/boards.py write             platforms/support/BOARD.md for every manifest, and the index
  tools/boards.py check             fails when a page is stale or a manifest is wrong (ci.sh deps)
  tools/boards.py record BOARD TEST LOG [--rev REV] [--date YYYY-MM-DD]
                                    a run on the board itself, from its log; then `write`

A level is never written by hand. A row takes the highest that its evidence shows:

  tested       the last recorded run on the board of a test that exercises it passed
  emulated     a test that boots an image in the board's emulator exercises it
  modeled      a test on a register model, or in the simulator (the board's twin), does
  host-tested  a linked library that has its own tests for the development machine, and that no
               test named here exercises
  unfinished   the row names a component and says what code this board has for it (`here`),
               and no test shows it working
  unstarted    nothing for this board, though a driver may exist (`driver`)
  not needed   the manifest says why the board does without

A test counts when the CMake files register it and do not disable it. Whether it passes is
for ci.sh to say; only a recorded run on the board carries its result here.

platforms/support/BOARD.json says what the tree cannot tell by itself:

  name, about  the board, and a sentence or two for the page
  directory    its directory under platforms/, if it has one
  phase        the phase that brings it up on hardware (its file's id), if there is one
  preset       the preset whose tests and images are the board's, if there is one
  emulator     {"name", "words", "not", "note"}: what stands in for the board. A test of the
               preset boots the emulator when its command has one of the word lists in
               `words` in a row, and none of those in `not` (another machine than the
               default); any other test named here is refused
  modeled_in   presets whose tests run off the board (default: linux-gcc)
  images       the images whose link graph gives the software table
  hardware     rows {"function", "component": [names], "here", "driver": [names], "note",
               "plan": ["15d: SD on real"], "not_needed": "reason"}. `here` says what code
               the board has for a component that no test shows; `driver` names, in place of
               `component`, one that nothing of this board uses yet. `plan` names an item
               by its phase and first words; while it is open the page shows those words as
               what is left. A driver that an image links and no row names is an error
  exercises    {test: [functions and library names]}: what the test really checks. Read the
               test before adding it: that an image links or boots a component is no evidence
  hardware_tests  {image: {"about", "expect": [regular expressions]}}: tests run on the board,
               each called what the image is; a log that has every one of them is a pass
  board_mark   {"expect": regular expression, "why"}: the line that only a run on the board
               itself has, and why an emulator's log cannot. `record` refuses a log without it

platforms/support/hardware-runs.json holds the recorded runs, and platforms/support/runs/
the log of each test's last one, both written by `record` alone. The kept log has no
address, no id of a virtual machine, and no name or path of this machine (`cleaned`); the
page quotes from it the lines that the test expects. The images and tests are read from the
CMake files (tools/cmake_tests.py): no build tree."""
import argparse
import datetime
import hashlib
import ipaddress
import json
import pathlib
import re
import socket
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import cmake_tests  # noqa: E402
from plan import items as plan_items  # noqa: E402

DIR = 'platforms/support'
RUNS = DIR + '/hardware-runs.json'
LOGS = DIR + '/runs'
HOST = 'linux-gcc'
LEVELS = ('tested', 'emulated', 'modeled', 'host-tested', 'unfinished', 'unstarted',
          'not needed')
KEYS = {'name', 'about', 'directory', 'phase', 'preset', 'emulator', 'modeled_in', 'images',
        'hardware', 'exercises', 'hardware_tests', 'board_mark'}
ROW_KEYS = {'function', 'component', 'here', 'driver', 'note', 'plan', 'not_needed'}
SHOWN = 3  # tests named in a row; the rest are counted


class Preset:
    """What one preset's CMake files say: its tests, its images' components."""

    def __init__(self, name, root):
        it = cmake_tests.interpret(name, str(root))
        # A disabled test shows nothing: it is as if it were not there.
        self.words = {t: w for t, w in it.words.items() if t not in it.disabled}
        self.dirs = {t: d for t, d in cmake_tests.dirs_of(it, str(root)).items()
                     if t not in it.disabled}
        entries = it.global_properties.get('VTR_MANIFEST_ENTRIES', '')
        self.components = {}  # name -> (kind, directory)
        for e in entries.split(';') if entries else ():
            c = json.loads(e)
            self.components[c['name']] = (
                c['kind'], pathlib.Path(c['dir']).relative_to(root).as_posix())
        self._links = it.links
        self._names = {'vtr_' + n.replace('-', '_'): n for n in self.components}
        self.targets = set(it.sources)

    def linked(self, image):
        """The components an image links, its own dependencies' too."""
        seen, todo = set(), [image]
        while todo:
            for target in self._links.get(todo.pop(), ()):
                if target not in seen:
                    seen.add(target)
                    todo.append(target)
        return {self._names[t] for t in seen if t in self._names}

    def test_links(self, test):
        """The components that the programs in a test's command link; None when it names no
        program of this build."""
        words = self.words[test]
        programs = set(re.findall(r'\$<TARGET_FILE(?:_DIR)?:([^>]+)>', ' '.join(words)))
        programs |= {w for w in words[:1] if w in self.targets}
        return set().union(*map(self.linked, programs)) if programs else None


class Tree:
    """The checkout as evidence. Each preset is read once."""

    def __init__(self, root):
        self.root = pathlib.Path(root)
        self._presets, self._plans = {}, {}
        path = self.root / RUNS
        self.runs = json.loads(path.read_text())['runs'] if path.exists() else []

    def preset(self, name):
        if name not in self._presets:
            self._presets[name] = Preset(name, self.root)
        return self._presets[name]

    def boards(self):
        return sorted(p.stem for p in (self.root / DIR).glob('*.json')
                      if p.name != 'hardware-runs.json')

    def manifest(self, board):
        return json.loads((self.root / DIR / (board + '.json')).read_text())

    def phase_file(self, phase):
        """The file of a phase id, open or done, relative to the root; None without one."""
        for d in ('plan', 'plan/done'):
            for p in sorted((self.root / d).glob('phase-*.md')):
                m = plan_items.PHASE_FILE.match(p.name)
                if m and m.group(1) == phase:
                    return '%s/%s' % (d, p.name)
        return None

    def plan_item(self, ref):
        """(file, item) of `PHASE: first words`; ValueError unless exactly one matches."""
        phase, _, words = ref.partition(': ')
        rel = self.phase_file(phase)
        if rel is None or not words:
            raise ValueError('no phase file for the plan item %r' % ref)
        if rel not in self._plans:
            self._plans[rel] = list(plan_items.walk(
                plan_items.parse(plan_items.read(str(self.root), rel))))
        found = [i for i in self._plans[rel] if i.text.startswith(words)]
        if len(found) != 1:
            raise ValueError('%d items of %s start with %r' % (len(found), rel, words))
        return rel, found[0]

    def last_run(self, board, test):
        runs = [r for r in self.runs if r['board'] == board and r['test'] == test]
        return runs[-1] if runs else None

    def log(self, board, test):
        """The kept log of the test's last run; '' without one, which `log_errors` reports."""
        path = self.root / log_name(board, test)
        return path.read_text() if path.exists() else ''

    def log_errors(self):
        """What is wrong with the kept logs: each last run has its own, as it was recorded."""
        last = {log_name(r['board'], r['test']): r for r in self.runs}
        errors = []
        for rel, run in last.items():
            path = self.root / rel
            if not path.exists() or digest(path.read_text()) != run['log_sha256']:
                errors.append('%s is not the log that was recorded' % rel)
        errors += ['%s is the log of no run' % p.relative_to(self.root)
                   for p in sorted((self.root / LOGS).glob('*'))
                   if p.relative_to(self.root).as_posix() not in last]
        return errors

    def changed_since(self, rev, directories):
        """Whether a file under the directories differs from its state at rev."""
        p = subprocess.run(['git', 'diff', '--quiet', rev, '--', *directories], cwd=self.root,
                           capture_output=True, text=True)
        if p.returncode > 1:
            raise ValueError('git does not know the revision %s of a recorded run: %s'
                             % (rev, p.stderr.strip()))
        return p.returncode == 1


class Row:
    """One line of a table: a level and what shows it."""

    def __init__(self, label, components, level, evidence, left=''):
        self.label, self.components, self.level = label, components, level
        self.evidence, self.left = evidence, left


def in_a_row(words, wanted):
    """Whether `wanted` stands in `words` as consecutive words; a program's name matches
    its path."""
    def same(have, want):
        return have == want or have.endswith('/' + want)
    n = len(wanted)
    return any(all(map(same, words[i:i + n], wanted)) for i in range(len(words) - n + 1))


def tests_text(names):
    names = sorted(names)
    text = ', '.join('`%s`' % n for n in names[:SHOWN])
    return text + (' and %d more' % (len(names) - SHOWN) if len(names) > SHOWN else '')


class Board:
    """A manifest beside its evidence. `errors` lists what is wrong with the manifest."""

    def __init__(self, tree, name):
        self.tree, self.id, self.m = tree, name, tree.manifest(name)
        self.errors = ['unknown key %r' % k for k in sorted(set(self.m) - KEYS)]
        self.mark = self.m.get('board_mark') or {'expect': '(?!)', 'why': 'no line is known'}
        if 'board_mark' not in self.m and any(r['board'] == name for r in tree.runs):
            self.errors.append('a run is recorded, and no `board_mark` shows where it ran')
        self.preset = tree.preset(self.m['preset']) if self.m.get('preset') else None
        self.host = tree.preset(HOST)
        self.linked = set()
        for image in self.m.get('images', ()):
            if self.preset is None or image not in self.preset.targets:
                self.errors.append('the preset has no image %r' % image)
            else:
                self.linked |= self.preset.linked(image)
        self.known = dict(self.host.components)
        self.known.update(self.preset.components if self.preset else {})
        self.kinds = {t: self._kind(t) for t in self.m.get('exercises', {})}
        self.hardware = [self._hardware(r) for r in self.m['hardware']]
        self.software = self._software()
        self._unnamed()
        self._unlinked()

    def _kind(self, test):
        """The level a passing `test` shows: tested, emulated or modeled; None is an error."""
        if test in self.m.get('hardware_tests', {}):
            return 'tested'
        if self.preset and test in self.preset.words:
            words, emulator = self.preset.words[test], self.m.get('emulator') or {}
            if (any(in_a_row(words, w) for w in emulator.get('words', ()))
                    and not any(in_a_row(words, w) for w in emulator.get('not', ()))):
                return 'emulated'
        for name in self.m.get('modeled_in', [HOST]):
            if test in self.tree.preset(name).words:
                return 'modeled'
        self.errors.append('%s is no test of the board: not registered, or it does not boot '
                           'the emulator' % test)
        return None

    def _evidence(self, name, components):
        """(level, evidence) from the tests that exercise `name`; (None, '') without any."""
        by = {}
        for test, names in self.m.get('exercises', {}).items():
            if name in names:
                by.setdefault(self.kinds[test], []).append(test)
        failed = ''
        passed = []
        for test in by.get('tested', ()):
            run = self.tree.last_run(self.id, test)
            if run and run['result'] == 'passed':
                if None in self.shown(test):
                    failed = 'the run on the board lacks what `%s` now expects; ' % test
                passed.append((run['date'], run['rev'], test))
            elif run:
                failed = 'failed on the board (`%s`, %s, %s); ' % (test, run['date'],
                                                                 run['rev'][:9])
        if passed and not failed:
            date, rev, _ = max(passed)
            level = 'tested'
            dirs = [self.known[c][1] for c in components if c in self.known]
            if dirs and self.tree.changed_since(rev, dirs):
                level = 'tested at %s, changed since' % rev[:9]
            return level, '%s, %s' % (tests_text(t for _, _, t in passed), date)
        for level in ('emulated', 'modeled'):
            if by.get(level):
                return level, failed + tests_text(by[level])
        return None, failed.rstrip('; ')

    def shown(self, test):
        """The line of the test's kept log for each thing it expects; None for one missing."""
        log = self.tree.log(self.id, test)
        return [line_of(log, e) for e in self.expected(test)]

    def expected(self, test):
        """What the test's log has to say: first that it ran on the board, then what it saw."""
        return [self.mark['expect'], *self.m['hardware_tests'][test]['expect']]

    def _left(self, refs):
        """Links to the open plan items among refs."""
        out = []
        for ref in refs:
            try:
                rel, item = self.tree.plan_item(ref)
            except ValueError as e:
                self.errors.append(str(e))
                continue
            if not item.ticked:
                phase, _, words = ref.partition(': ')
                out.append('[%s](../../%s): %s' % (phase, rel, words))
        return '; '.join(dict.fromkeys(out)).replace('|', '\\|')

    def _hardware(self, r):
        name, components = r['function'], r.get('component', [])
        self.errors += ['%s: unknown key %r' % (name, k) for k in sorted(set(r) - ROW_KEYS)]
        self.errors += ['%s: no component %r' % (name, c) for c in components
                        if c not in self.known]
        left = self._left(r.get('plan', ()))
        level, evidence = self._evidence(name, components)
        if 'not_needed' in r:
            if level or left:
                self.errors.append('%s is not needed, yet has a test or an open plan item' % name)
            return Row(name, components, 'not needed', r['not_needed'])
        drivers = r.get('driver', [])
        self.errors += ['%s: no component %r' % (name, c) for c in drivers if c not in self.known]
        if drivers and (components or level):
            self.errors.append('%s has a component or a test, so its driver is one' % name)
        if level is None:
            level = 'unfinished' if components else 'unstarted'
            if components and 'here' not in r:
                self.errors.append('%s: no test shows it: say what code this board has for it '
                                   '(`here`), or name the component as a `driver` that nothing '
                                   'here uses' % name)
            elif components:
                evidence = '. '.join(x for x in (evidence or 'no test shows it', r['here']) if x)
            elif drivers:
                evidence = 'the driver exists: ' + component_text(self, drivers)
        elif 'here' in r:
            self.errors.append('%s has a test: `here` is for a row without one' % name)
        note = r.get('note', '')
        return Row(name, components, level, '. '.join(x for x in (evidence, note) if x), left)

    def _software(self):
        named = {c for r in self.m['hardware'] for c in r.get('component', ())}
        rows = []
        for c in sorted(self.linked - named):
            kind, directory = self.known[c]
            if kind != 'portable':
                continue
            level, evidence = self._evidence(c, [c])
            if level is None:
                own = any(d == directory or d.startswith(directory + '/')
                          for d in self.host.dirs.values())
                level = 'host-tested' if own else 'unfinished'
                evidence = evidence or ('its own tests' if own else 'linked, no test')
            rows.append(Row(c, [c], level, evidence))
        return rows

    def _unnamed(self):
        """A driver nobody lists would vanish from the page, and so would a test's claim."""
        named = {c for r in self.m['hardware'] for c in r.get('component', ())}
        for c in sorted(self.linked - named):
            if self.known[c][0] not in ('portable', 'tool'):
                self.errors.append('an image links %s, and no hardware row names it' % c)
        functions = [r['function'] for r in self.m['hardware']]
        self.errors += ['two rows are called %r' % f for f in sorted(set(functions))
                        if functions.count(f) > 1]
        rows = set(functions) | {r.label for r in self.software}
        for test, names in self.m.get('exercises', {}).items():
            self.errors += ['%s exercises %r, which is no row' % (test, n)
                            for n in names if n not in rows]

    def _unlinked(self):
        """A test cannot exercise what its program does not link: each test of a row links one
        of its components, and each component is linked by one of the row's tests."""
        presets = ([self.preset] if self.preset else []) + [
            self.tree.preset(n) for n in self.m.get('modeled_in', [HOST])]
        links = {}
        for test in self.m.get('exercises', {}):
            preset = next((p for p in presets if test in p.words), None)
            links[test] = preset.test_links(test) if preset else None
        for test in self.m.get('hardware_tests', {}):  # each is called what its image is
            if self.preset is None or test not in self.preset.targets:
                self.errors.append('the preset has no image %r to run on the board' % test)
            else:
                links[test] = self.preset.linked(test)
        for r in self.hardware + self.software:
            tests = [t for t, names in self.m.get('exercises', {}).items()
                     if r.label in names and t in links]
            known = [t for t in tests if links[t] is not None]
            self.errors += ['%s exercises %r, yet its program links none of its components'
                            % (t, r.label) for t in known
                            if r.components and not links[t] & set(r.components)]
            if known and known == tests:
                linked = set().union(*(links[t] for t in known))
                self.errors += ['%s: no test named for it links %s' % (r.label, c)
                                for c in r.components if c not in linked]

    def counts(self, rows):
        return [sum(r.level.split(' at ')[0] == level for r in rows) for level in LEVELS]


# ---- pages -----------------------------------------------------------------------------

HEAD = '<!-- generated by tools/boards.py write from %s: do not edit by hand -->\n'


def summary(counts):
    return ', '.join('%d %s' % (n, level) for n, level in zip(counts, LEVELS) if n)


def table(head, rows):
    return ['| %s |' % ' | '.join(head), '|%s' % ('---|' * len(head))] + [
        '| %s |' % ' | '.join(cells) for cells in rows]


def component_text(tree_board, names):
    return ', '.join('[`%s`](../../%s/README.md)' % (n, tree_board.known[n][1])
                     if n in tree_board.known else '`%s`' % n for n in names) or '-'


def last_runs(board):
    """The last run of each of the board's own tests that has one, in the manifest's order."""
    runs = [board.tree.last_run(board.id, t) for t in board.m.get('hardware_tests', {})]
    return [r for r in runs if r]


def on_the_board(board):
    """The sentence about runs on the board itself."""
    runs = last_runs(board)
    if not runs:
        return ('No run on the board itself is recorded in `hardware-runs.json`, so nothing '
                'here is "tested".')
    good = sum(r['result'] == 'passed' for r in runs)
    return ('[Run on the board itself](#runs-on-the-board): %d of its %d tests, last on %s; '
            '%d passed.' % (len(runs), len(board.m['hardware_tests']),
                            max(r['date'] for r in runs), good))


def runs_text(board):
    """The section about the runs: how each test was run, and what its log shows."""
    out = ['', '## Runs on the board', '',
           'The last run of each test, by an image built from the revision given. Quoted are the '
           'lines of its log that make it a pass; the log is kept without addresses. The first '
           'one shows that it ran on the board: %s.' % board.mark['why']]
    for run in last_runs(board):
        test = run['test']
        out += ['', '**`%s`: %s**, %s at %s ([log](%s)). %s.' % (
            test, run['result'], run['date'], run['rev'][:9],
            log_name(board.id, test)[len(DIR) + 1:], board.m['hardware_tests'][test]['about']),
            '', '```text']
        for expected, line in zip(board.expected(test), board.shown(test)):
            text = line if line is not None else 'NOT IN THE LOG: ' + expected
            if text != out[-1]:  # one line may show two things
                out.append(text)
        out.append('```')
    return out


def page(board):
    m = board.m
    out = [HEAD % (board.id + '.json'), '# %s: support' % m['name'], '']
    out += ['**Hardware: %s.**' % summary(board.counts(board.hardware))]
    if board.software:
        out[-1] += ' Libraries: %s.' % summary(board.counts(board.software))
    out += [on_the_board(board), '', m['about']]
    emulator = m.get('emulator')
    if emulator:
        out[-1] += ' Emulator: %s.' % emulator['name'] + (
            ' ' + emulator['note'] if emulator.get('note') else '')
    links = []
    if m.get('directory'):
        links.append('[the board\'s README](../../%s/README.md)' % m['directory'])
    if m.get('phase'):
        rel = board.tree.phase_file(m['phase'])
        if rel is None:
            board.errors.append('no phase file %r' % m['phase'])
        links.append('[its bring-up on hardware](../../%s)' % rel)
    links.append('[what the levels mean](README.md#the-levels)')
    out += ['', 'See ' + ', '.join(links) + '.', '', '## Hardware', '']
    out += table(('Function', 'Level', 'Component', 'Evidence', 'Left to do'), [
        (r.label, '**%s**' % r.level, component_text(board, r.components), r.evidence or '-',
         r.left or '-') for r in board.hardware])
    if last_runs(board):
        out += runs_text(board)
    out += ['', '## Libraries', '']
    if not board.software:
        out += ['The board has no image yet, so no library is linked.']
        return '\n'.join(out) + '\n'
    out += ['What %s %s, by the build files.' % (
        ' and '.join(', '.join('`%s`' % i for i in m['images']).rsplit(', ', 1)),
        'link' if len(m['images']) > 1 else 'links'), '']
    groups = {}
    for r in board.software:
        groups.setdefault((r.level, r.evidence), []).append(r.label)
    out += table(('Level', 'Component', 'Evidence'), [
        ('**%s**' % level, component_text(board, names), evidence)
        for (level, evidence), names in sorted(
            groups.items(), key=lambda g: (LEVELS.index(g[0][0].split(' at ')[0]), g[1]))])
    return '\n'.join(out) + '\n'


INDEX = '''# Board support

How far each board has come, from evidence in the tree: a test, a plan item or a recorded
run, never a claim. A page lists every function of the board and every library its image
links. The counts below are the hardware functions.

%s

## The levels

Except for "tested", a level says that such a test is registered in the build files (a
disabled one does not count), not that it passed today: `tools/ci.sh` runs them. Some need a
program that not every machine has, and skip without it. `hello_web_qemu` and its Hyper-V
counterpart skip where there is no chronyd or no curl with HTTP/3, and they are the only
evidence for many of the libraries on the pages of the UEFI and Hyper-V boards.

- **tested**: a recorded run on the board itself passed. If the component changed after
  that run, the row says so. A page with such runs quotes them.
- **emulated**: a test boots an image in an emulator of the board and exercises the
  component. A component that a booted image only links is not emulated.
- **modeled**: a test exercises it against a register model, or in the simulator (the
  board's simulated twin). No emulator test does.
- **host-tested**: a library that has its own tests, which run on the development machine;
  no test shows it on this board or its emulator.
- **unfinished**: there is code for it on this board, and no test shows it working.
- **unstarted**: there is no code for it on this board. Where the driver exists already,
  the row says so.
- **not needed**: the board does without it, for the reason given.

The pages are written by `tools/boards.py write` from a manifest per board (`BOARD.json`)
and `hardware-runs.json`, which `tools/boards.py record` fills from the log of a run on the
board.
'''


def index(boards):
    rows = [('[%s](%s.md)' % (b.m['name'], b.id), *(str(n) for n in b.counts(b.hardware)))
            for b in boards]
    return HEAD % 'the manifests here' + '\n' + INDEX % '\n'.join(
        table(('Board', *LEVELS), rows))


def pages(tree):
    """({file: text}, [error]) of every page."""
    boards = [Board(tree, b) for b in tree.boards()]
    log_errors = tree.log_errors()
    out = {'%s/%s.md' % (DIR, b.id): page(b) for b in boards}
    out[DIR + '/README.md'] = index(boards)
    names = {b.id for b in boards}
    errors = ['%s/%s.json: %s' % (DIR, b.id, e) for b in boards for e in b.errors]
    errors += ['%s: a run on %r, which has no manifest' % (RUNS, r['board'])
               for r in tree.runs if r['board'] not in names]
    return out, errors + log_errors


def cmd_write(root):
    out, errors = pages(Tree(root))
    for e in errors:
        print('[FAIL] boards: ' + e)
    if errors:
        return 1
    for rel, text in out.items():
        path = root / rel
        if not path.exists() or path.read_text() != text:
            path.write_text(text)
            print('boards: wrote ' + rel)
    return 0


def cmd_check(root):
    out, errors = pages(Tree(root))
    for p in sorted((root / DIR).glob('*.md')):
        if '%s/%s' % (DIR, p.name) not in out:
            errors.append('%s/%s: no manifest makes this page' % (DIR, p.name))
    for rel, text in out.items():
        path = root / rel
        if not errors and (not path.exists() or path.read_text() != text):
            errors.append('%s is stale: run tools/boards.py write' % rel)
    for e in errors:
        print('[FAIL] boards: ' + e)
    if not errors:
        print('boards: %d pages, 0 problems' % len(out))
    return 1 if errors else 0


# ---- recorded runs ---------------------------------------------------------------------

def log_name(board, test):
    return '%s/%s-%s.txt' % (LOGS, board, test)


def digest(text):
    return hashlib.sha256(text.encode()).hexdigest()


def line_of(log, expected):
    """The line of the log where the expected expression begins to match; None without one."""
    m = re.search(expected, log)
    return log[log.rfind('\n', 0, m.start()) + 1:].partition('\n')[0] if m else None


def cleaned(text, machine):
    """The log as it may be kept: no colours, and no address, id or name of a machine or a
    network. Of Hyper-V's own log, which hv_run.py prints after the console, only the lines
    stay that say when the machine started, booted and stopped."""
    text = re.sub('\x1b\\[[0-9;?]*[A-Za-z]', '', text).replace('\r', '').replace('\0', '')
    text = re.sub(r"(?<=^--- Hyper-V's log\n)(?:(?!--- ).*\n)*", lambda m: ''.join(re.findall(
        r"^\S+ (?:18[56]\d\d) '.* (?:started successfully|booted an operating system|"
        r"by the guest operating system).*\n", m[0], re.M)), text, flags=re.M)
    text = re.sub(r'(?i)\b[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}\b', '<id>', text)
    text = re.sub(r'(?i)(?<![\w:-])[0-9a-f]{2}(?:[:-][0-9a-f]{2}){5}(?![\w:-])', '<mac>', text)
    text = re.sub(r'(?<![\w/.:<])/(?:home|tmp|mnt|root)/(?:[^\s/]+/)*', '', text)  # a file's name

    def address(m):
        for tail in ('', ':'):  # the colon of "fe80::1: up" is the sentence's
            try:
                ipaddress.ip_address(m[0].removesuffix(tail))
            except ValueError:
                continue
            return '<address>' + tail
        return m[0]
    text = re.sub(r'\b\d{1,3}(?:\.\d{1,3}){3}\b', address, text)
    text = re.sub(r'(?i)(?<![\w:])[0-9a-f]{1,4}(?::[0-9a-f]{0,4}){2,7}(?![\w:])', address, text)
    if machine:
        text = re.sub(r'(?i)(?<!\w)%s(?!\w)' % re.escape(machine), '<machine>', text)
    return text.strip('\n') + '\n'


def git(root, *args):
    p = subprocess.run(['git', *args], cwd=root, capture_output=True, text=True)
    if p.returncode:
        raise ValueError('git %s: %s' % (' '.join(args), p.stderr.strip()))
    return p.stdout.strip()


def revision(root, rev):
    """The full name of rev. Without one, HEAD's, if no tracked file differs from it: the
    image that ran must be what the revision builds."""
    if rev is None and git(root, 'status', '--porcelain', '--untracked-files=no'):
        raise ValueError('the tree has uncommitted changes: name the revision that the image '
                         'was built from (--rev)')
    return git(root, 'rev-parse', '--verify', (rev or 'HEAD') + '^{commit}')


def cmd_record(root, board, test, log, rev, date):
    tree = Tree(root)
    if board not in tree.boards():
        raise ValueError('no board %r; there are %s' % (board, ', '.join(tree.boards())))
    tests = tree.manifest(board).get('hardware_tests', {})
    if test not in tests:
        raise ValueError('%s has no hardware test %r; it has %s'
                         % (board, test, ', '.join(sorted(tests)) or 'none'))
    expected = tests[test]['expect']
    text = cleaned(pathlib.Path(log).read_bytes().decode(errors='replace'), socket.gethostname())
    if not text.strip() or not expected:
        raise ValueError('the log is empty, or the test expects nothing: that shows no run')
    mark = tree.manifest(board).get('board_mark')
    if not mark or line_of(text, mark['expect']) is None:
        raise ValueError('nothing in the log shows that it is from the board and not from an '
                         'emulator: ' + ('no line has %r (%s)' % (mark['expect'], mark['why'])
                                         if mark else 'the manifest knows no such line '
                                         '(`board_mark`)'))
    missing = [e for e in expected if line_of(text, e) is None]
    datetime.date.fromisoformat(date)
    run = {'board': board, 'test': test, 'rev': revision(root, rev), 'date': date,
           'result': 'failed' if missing else 'passed', 'log_sha256': digest(text)}
    kept = root / log_name(board, test)
    kept.parent.mkdir(exist_ok=True)
    kept.write_text(text)
    (root / RUNS).write_text(json.dumps({'runs': tree.runs + [run]}, indent=1) + '\n')
    print('boards: recorded %s on %s: %s' % (test, board, run['result']))
    for e in missing:
        print('  not in the log: ' + e)
    return cmd_write(root)


def main(argv, root=ROOT):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    sub.add_parser('write')
    sub.add_parser('check')
    rec = sub.add_parser('record')
    rec.add_argument('board')
    rec.add_argument('test')
    rec.add_argument('log')
    rec.add_argument('--rev')
    rec.add_argument('--date', default=datetime.date.today().isoformat())
    a = ap.parse_args(argv)
    try:
        if a.cmd == 'record':
            return cmd_record(root, a.board, a.test, a.log, a.rev, a.date)
        return cmd_write(root) if a.cmd == 'write' else cmd_check(root)
    except (ValueError, OSError, cmake_tests.Unsupported) as e:
        print('[FAIL] boards: %s' % e)
        return 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))

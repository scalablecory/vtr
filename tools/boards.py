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
  host-tested  a linked library whose own tests run on the development machine, and that no
               test named here exercises
  unfinished   the row names a component, so there is code, and no test shows it working
  unstarted    the row names no component: there is no code
  not needed   the manifest says why the board does without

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
  hardware     rows {"function", "component": [names], "note", "plan": ["15d: SD on real"],
               "not_needed": "reason"}. `plan` names an item by its phase and first words;
               while it is open the page shows those words as what is left. A driver that
               an image links and no row names is an error
  exercises    {test: [functions and library names]}: what the test really checks. Read the
               test before adding it: that an image links or boots a component is no evidence
  hardware_tests  {test: {"about", "expect": [regular expressions]}}: tests run on the board;
               a log that has every one of them is a pass

platforms/support/hardware-runs.json holds the recorded runs, written by `record` alone.
The images and tests are read from the CMake files (tools/cmake_tests.py): no build tree."""
import argparse
import datetime
import hashlib
import json
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import cmake_tests  # noqa: E402
from plan import items as plan_items  # noqa: E402

DIR = 'platforms/support'
RUNS = DIR + '/hardware-runs.json'
HOST = 'linux-gcc'
LEVELS = ('tested', 'emulated', 'modeled', 'host-tested', 'unfinished', 'unstarted',
          'not needed')
KEYS = {'name', 'about', 'directory', 'phase', 'preset', 'emulator', 'modeled_in', 'images',
        'hardware', 'exercises', 'hardware_tests'}
ROW_KEYS = {'function', 'component', 'note', 'plan', 'not_needed'}
SHOWN = 3  # tests named in a row; the rest are counted


class Preset:
    """What one preset's CMake files say: its tests, its images' components."""

    def __init__(self, name, root):
        it = cmake_tests.interpret(name, str(root))
        self.words = it.words
        self.dirs = cmake_tests.dirs_of(it, str(root))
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
        if level is None:
            level = 'unfinished' if components else 'unstarted'
            if components and not evidence:
                evidence = 'no test shows it'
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
        links = {}  # of the registered tests; one on the board itself is not in the build files
        for test in set(self.m.get('exercises', {})) - set(self.m.get('hardware_tests', {})):
            preset = next((p for p in presets if test in p.words), None)
            links[test] = preset.test_links(test) if preset else None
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


def on_the_board(board):
    """The sentence about runs on the board itself."""
    runs = [r for r in board.tree.runs if r['board'] == board.id]
    if not runs:
        return ('No run on the board itself is recorded in `hardware-runs.json`, so nothing '
                'here is "tested".')
    last = runs[-1]
    return 'Last recorded run on the board: `%s`, %s, %s (%s).' % (
        last['test'], last['result'], last['date'], last['rev'][:9])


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

- **tested**: a recorded run on the board itself passed. If the component changed after
  that run, the row says so.
- **emulated**: a test boots an image in an emulator of the board and exercises the
  component. A component that a booted image only links is not emulated.
- **modeled**: a test exercises it against a register model, or in the simulator (the
  board's simulated twin). No emulator test does.
- **host-tested**: a library whose own tests pass on the development machine; no test
  shows it on this board or its emulator.
- **unfinished**: there is code for it, and no test shows it working for the board.
- **unstarted**: there is no code for it.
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
    out = {'%s/%s.md' % (DIR, b.id): page(b) for b in boards}
    out[DIR + '/README.md'] = index(boards)
    names = {b.id for b in boards}
    errors = ['%s/%s.json: %s' % (DIR, b.id, e) for b in boards for e in b.errors]
    errors += ['%s: a run on %r, which has no manifest' % (RUNS, r['board'])
               for r in tree.runs if r['board'] not in names]
    return out, errors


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
    data = pathlib.Path(log).read_bytes()
    if not data.strip() or not expected:
        raise ValueError('the log is empty, or the test expects nothing: that shows no run')
    text = data.decode(errors='replace')
    missing = [e for e in expected if not re.search(e, text)]
    datetime.date.fromisoformat(date)
    run = {'board': board, 'test': test, 'rev': revision(root, rev), 'date': date,
           'result': 'failed' if missing else 'passed',
           'log_sha256': hashlib.sha256(data).hexdigest()}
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

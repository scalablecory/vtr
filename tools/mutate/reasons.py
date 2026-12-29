"""Why a change may alter an entry's verdict: `--since`'s rules. Each old entry gets every
reason that applies, and is run when one of them is in RUN, or is one that `--reason` asks
for (`entry` is a new entry, or one whose own text changed):

  function       its quoted text, or the function around it, changed
  file scope      code outside functions changed in its file (a macro, a type, an include)
  unknown         a change that cannot be placed: a file that cannot be split, or was renamed
  build           a CMake file, preset or toolchain its test is built with changed, and not
                  only by gaining tests or targets (cmake_added.py)
  case            a test case it can run (its filter counts) changed, went, or is new and
                  matches the filter
  helper          other code of its test files changed, or an addition there may reach the
                  old cases (a file-scope object, an overload, a fixture's hook)
  survivor        its test files only gained cases, and it is an expected survivor
  other function  another function of the mutated file changed
  program         a source of the test program, or a file the command names, changed

and is left out, and counted in the output, when it has only these:

  new cases       its test files only gained cases: a new case can only kill more
  other cases     its filter leaves out every case that changed
  elsewhere       a file the test program is linked or compiled with changed outside its
                  tests (`--all-inputs` runs these)

A README, a changelog, a mutation spec, a comment and a mode change are no reason. The rules
are measured on every verdict that is recorded to have changed (tools/mutate/history.json,
tools/mutate/replay.py): RUN selects 19 of 20, `--all-inputs` the last as well, a netstack
entry whose cause was in another part of its program. A rule that ran only the entries whose
quoted line or function changed selected 11, and was left out (tools.md A1)."""
import os
import re
import sys

from . import cmake_added
from . import includes
from . import since
from . import units

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import cmake_tests  # noqa: E402  reads the CMake files without a configure

RUN = ('entry', 'function', 'file scope', 'unknown', 'build', 'case', 'helper', 'survivor',
       'other function', 'program')
LEFT_OUT = ('elsewhere', 'new cases', 'other cases')
# The reasons that come from the entry's own text or file; the others from its oracle.
OWN = ('entry', 'function', 'file scope', 'other function')

NO_INPUT = re.compile(r'(?:^|/)(?:README\.md|CHANGELOG\.md|[^/]*mutations\.json)$')
# CMake commands that define or describe one test or program, by their first argument.
ABOUT_ONE = re.compile(r'(?:vtr_(?:test|fuzz|example|benchmark)|add_test|add_executable|'
                       r'set_tests_properties)$')
# Those that define or describe one library, program or directory.
ABOUT_TARGET = re.compile(r'(?:add_(?:library|custom_target|subdirectory)|vtr_(?:app|library)|'
                          r'set_target_properties|target_\w+)$')


def reads(path):
    try:
        with open(path, encoding='utf-8', errors='replace') as f:
            return f.read()
    except OSError:
        return None


class Change:
    """What changed in the tree at `root`: `changed`, paths relative to it; `old_text(path)`
    a file's text before, None when it did not exist; `tables` a spec.CtestTables or None;
    `files()` every tracked path. `ignore_added`: a new file is no reason."""

    def __init__(self, root, changed, old_text, tables=None, files=None, ignore_added=False):
        self.root, self.tables, self.files = root, tables, files or (lambda: ())
        self.old_text = {p: old_text(p) for p in changed}
        self.new_text = {p: reads(os.path.join(root, p)) for p in changed}
        self.code = {p for p in changed if not NO_INPUT.search(p) and self.differs(p)
                     and not (ignore_added and self.old_text[p] is None)}
        # What thousands of entries ask about the same oracles and files, answered once.
        self.ordered = sorted(self.code)
        self.linked = [p for p in self.ordered if '/tests/' not in p and
                       p.endswith(includes.SOURCES + includes.HEADERS)]
        self.beside = {}  # {directory: the changed files in it}
        for p in self.ordered:
            self.beside.setdefault(os.path.dirname(p), []).append(p)
        self.near, self.below, self.gains = {}, {}, {}
        self.deltas, self.cmake, self.closures, self.graph = {}, {}, {}, None
        self.places = {}  # {id(entry): {reason: the first changed file that gives it}}

    def differs(self, p):
        a, b = self.old_text[p], self.new_text[p]
        if a is None or b is None:
            return True
        x, y = since.without_comments(p, a), since.without_comments(p, b)
        return a != b if x is None or y is None else x != y

    def delta(self, p):
        """The units.Delta of a changed file, None when it cannot be told."""
        if p not in self.deltas:
            a, b = self.old_text[p], self.new_text[p]
            self.deltas[p] = None if a is None or b is None else units.delta(p, a, b)
        return self.deltas[p]

    # -- the mutated file

    def own(self, m, f):
        d, text = self.delta(f), self.new_text[f]
        at = text.find(m['from']) if text else -1
        if d is None or at < 0:
            return 'unknown'
        first = text.count('\n', 0, at) + 1
        hit = d.at(first, first + m['from'].rstrip('\n').count('\n'))
        if hit & (d.changed | d.gained):
            return 'function'
        return 'file scope' if d.scope or self.added_scope(f) else 'other function'

    def added_scope(self, f):
        """Whether the mutated file gained file-scope code that may reach the old."""
        old, new = (units.split(f, t[f]) for t in (self.old_text, self.new_text))
        return old.scope != new.scope

    # -- the oracle

    def of_test_file(self, m, p, in_files):
        """The reasons a changed file among the entry's tests gives."""
        if self.old_text[p] is None and self.new_text[p] is not None:
            return self.of_new_test_file(m, p, in_files)
        d = self.delta(p)
        if d is None:
            return {'unknown'}
        out = set()
        wanted = case_filter(m)
        if any(units.is_case(k) and wanted(p, k[0]) for k in d.changed):
            out.add('case')
        if d.scope or d.reaches or any(not units.is_case(k) for k in d.changed):
            out.add('helper')
        if narrowed(m) and any(units.is_case(k) and wanted(p, k[0]) for k in d.gained):
            out.add('case')
        if not out:
            # A difference no piece shows (a string's indentation) is not only new cases.
            only_new = d.gained or d.added
            out.add('other cases' if d.changed else 'new cases' if only_new else 'helper')
        return out

    def of_new_test_file(self, m, p, in_files):
        """A new file is only new cases, unless the filter matches one, or the program it is
        now a part of runs more than its cases (a file-scope object, an operator it
        replaces). What a header changes for the old files comes with their change."""
        out = {'new cases'}
        if p not in self.gains:
            self.gains[p] = units.delta(p, '', self.new_text[p])
        d = self.gains[p]
        if in_files and d is not None:
            wanted = case_filter(m)
            if narrowed(m) and any(units.is_case(k) and wanted(p, k[0]) for k in d.gained):
                out.add('case')
            if p.endswith(units.C_FAMILY) and d.reaches:
                out.add('helper')
        return out

    def reasons(self, m):
        """Every reason of the old entry `m`; `places` gets the file of each, but the entry's
        own."""
        out, place = set(), self.places.setdefault(id(m), {})
        own = since.relative(m['file'], self.root)
        if own in self.code:
            out.add(self.own(m, own))
        tests, dirs_of = self.tables, getattr(self.tables, 'dirs', None)
        files, dirs, trees = since.oracle_inputs(m, self.root, tests, dirs_of)
        for p in self.of_oracle(files, dirs, trees):
            if p == own:
                continue
            tested = '/tests/' in p or p.startswith('tests/')
            why = self.of_test_file(m, p, p in files) if tested else {'program'}
            out |= why
            for reason in why:
                place.setdefault(reason, p)
        if 'new cases' in out and m.get('expect') == 'survives':
            out.add('survivor')
        if any(name not in table for names, preset in self.oracle_tests(m)
               for table in [tests(preset) if tests else None] if table for name in names):
            out.add('unknown')  # its test is gone
        how = self.built_differently(m)
        if how:
            out.add('build')
            place['build'] = how
        if self.elsewhere(m, own, files, trees):
            out.add('elsewhere')
        return out

    def of_oracle(self, files, dirs, trees):
        """The changed files that an oracle with these inputs (since.oracle_inputs) is made of."""
        key = frozenset(files), frozenset(dirs), frozenset(trees)
        if key not in self.near:
            self.near[key] = [p for p in self.ordered if p in files or under(p, trees) or
                              not p.endswith(since.SOURCE_EXTENSIONS) and under(p, dirs)]
        return self.near[key]

    # -- the build

    def oracle_tests(self, m):
        """[(test names, preset)] the entry's oracle runs."""
        if m.get('cmd'):
            calls = since.check_py_tests(since.cmd_words(m['cmd']))[0]
            return [(n, p or m.get('preset') or 'linux-gcc') for n, p in calls]
        return [([n for n in m.get('test', '').split(',') if n],
                 m.get('preset') or 'linux-gcc')]

    def built_differently(self, m):
        """The changed CMake file, preset or toolchain that builds its test in another way, or
        None."""
        touched = [p for p in self.ordered if p.endswith(('CMakeLists.txt', '.cmake'))
                   or p == 'CMakePresets.json']
        if not touched:
            return None
        for names, preset in self.oracle_tests(m):
            where = (self.tables.dirs(preset) if self.tables else None) or {}
            for name in names:
                about = {name, *self.wrapped(preset, name)}
                for p in touched:
                    if p == 'CMakePresets.json':
                        hit = self.preset_differs(preset)
                    elif p.startswith('cmake/toolchains/'):
                        hit = p == self.toolchain(preset)
                    elif p.startswith('cmake/'):
                        hit = self.cmake_differs(p, about)
                    else:
                        d = os.path.dirname(p)
                        here = where.get(name, '')
                        hit = (not d or here == d or here.startswith(d + '/')) \
                            and self.cmake_differs(p, about)
                    if hit:
                        return p
        return None

    def wrapped(self, preset, name):
        table = self.tables.targets(preset) if hasattr(self.tables, 'targets') else None
        return (table or {}).get(name, ())

    def preset_differs(self, preset):
        if ('preset', preset) not in self.cmake:
            got = []
            for text in (self.old_text, self.new_text):
                try:
                    got.append(cmake_tests.preset_of(text['CMakePresets.json'], preset, ''))
                except (cmake_tests.Unsupported, ValueError, KeyError, TypeError):
                    got.append(None)
            self.cmake['preset', preset] = None in got or got[0] != got[1]
        return self.cmake['preset', preset]

    def toolchain(self, preset):
        try:
            path = cmake_tests.preset_variables(preset, self.root)[1]
        except (cmake_tests.Unsupported, OSError, ValueError, KeyError):
            return None
        return path and since.relative(path, self.root)

    def cmake_differs(self, p, about):
        """Whether the CMake file `p` changed for the tests or targets `about`: a command
        that defines another test, or only gained a source file, does not count."""
        if p not in self.cmake:
            old, new = (commands(t[p]) for t in (self.old_text, self.new_text))
            self.cmake[p] = None if old is None or new is None else command_changes(old, new)
        got = self.cmake[p]
        return got is None or any(who is None or who in about for who in got)

    # -- what it links

    def elsewhere(self, m, own, files, trees):
        """Whether another file its test program is built from changed. Of a command that is
        no `check.py test`, all that is known is that it tests the mutated file, so: a file
        of the same directory."""
        if m.get('cmd') and not since.check_py_tests(since.cmd_words(m['cmd']))[0]:
            return any(p != own and p not in files
                       for p in self.beside.get(os.path.dirname(own), ()))
        code = [p for p in self.linked if p != own and p not in files]
        if not code:
            return False
        roots = {f for f in files if f.endswith(includes.SOURCES)}
        for names, preset in self.oracle_tests(m):
            table = self.tables(preset) if self.tables else None
            for name in names:
                for target in self.wrapped(preset, name):
                    roots |= self.sources(preset, target)
                if table and table.get(name):
                    roots |= {since.relative(s, self.root) for s in table[name]}
        if self.graph is None:
            self.graph = includes.Includes(self.root, self.files())
        if trees:  # a script test: its directory's sources are its programs'
            where = frozenset(trees)
            if where not in self.below:
                self.below[where] = {f for f in self.graph.files if f.endswith(includes.SOURCES)
                                     and under(f, trees)}
            roots |= self.below[where]
        key = frozenset(roots)
        if key not in self.closures:
            self.closures[key] = self.graph.closure(roots)
        return any(p in self.closures[key] for p in code)

    def sources(self, preset, target):
        table = self.tables.target_sources(preset) if hasattr(
            self.tables, 'target_sources') else None
        return {since.relative(s, self.root) for s in (table or {}).get(target, ())}


def under(path, dirs):
    return any(path.startswith(d + '/') for d in dirs if d != '.') or '.' in dirs


def narrowed(m):
    return bool(m.get('filter') or unittest_filters(m))


def unittest_filters(m):
    words = since.cmd_words(m['cmd']) if m.get('cmd') else []
    return [b for a, b in zip(words, words[1:]) if a == '-k']


def case_filter(m):
    """wanted(file, case): whether the entry's oracle can run that case (check.py's filter
    is a part of its name; unittest's -k a part of file.Class.method, or a pattern)."""
    if m.get('filter'):
        return lambda path, name: m['filter'] in name
    ks = unittest_filters(m)
    if not ks or any('*' in k for k in ks):
        return lambda path, name: True
    return lambda path, name: any(k in '%s.%s' % (os.path.splitext(os.path.basename(path))[0],
                                                  name) for k in ks)


def commands(text):
    """[(command, words)] of a CMake file's text, None when it cannot be read."""
    try:
        return [(name, tuple(a.text for a in args))
                for name, args, _ in cmake_tests.parse(text or '')]
    except (cmake_tests.Unsupported, IndexError, ValueError):
        return None


def command_changes(old, new):
    """What the difference between two command lists is about: a set of test or target names,
    with None for a command that may concern any. A block for a test or target that the file only
    gained (cmake_added.py) is about the names it adds."""
    new, out = cmake_added.without_added(old, new)
    was, now = list(old), list(new)
    for c in old:
        if c in now:
            now.remove(c)
            was.remove(c)
    for name, words in list(now):
        for other in was:
            if other[0] == name and subject(other[1]) == subject(words) and \
                    only_gained_sources(other[1], words):
                was.remove(other)
                now.remove((name, words))
                break
    named = '\n'.join(w for _, words in old for w in words)
    for name, words in was + now:
        who = subject(words)
        if (name, words) in now and ABOUT_TARGET.match(name) and who and who not in named:
            continue  # it describes a target or directory the old text never names
        out.add(who if ABOUT_ONE.match(name) else None)
    return out


def subject(words):
    """The test or target a command is about: its NAME, or its first word."""
    if words[:1] == ('NAME',):
        words = words[1:]
    return words[0] if words else ''


def only_gained_sources(old, new):
    extra = units.additions(old, new)
    return extra is not None and all(re.search(r'\.(?:cpp|cc|c|S|hpp|h|py)$', w)
                                     for w in extra)


def told(why, places=None):
    """An entry's reasons in words, in their order: `function, program (tools/x.py)`. Those that
    alone would leave it out only when it has no other."""
    order = RUN if any(r in RUN for r in why) else LEFT_OUT
    return ', '.join(r + (' (%s)' % places[r] if places and r in places else '')
                     for r in order if r in why)


def main_reason(reasons):
    """The one reason a selected entry is counted under."""
    return next((r for r in RUN + LEFT_OUT if r in reasons), None)

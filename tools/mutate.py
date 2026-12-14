#!/usr/bin/env python3
"""Mutation check: does a test fail when the behaviour it claims to test is broken?

    tools/mutate.py FILE --from OLD --to NEW TEST [FILTER] [-p PRESET]
    tools/mutate.py FILE --from OLD --to NEW --cmd 'COMMAND' [--timeout S]
    tools/mutate.py --spec MUTATIONS.json [--since REV] [--only N,..] [--match RX] [-p P]
    tools/mutate.py ... [--compile] [--no-baseline] [--at REV]
    tools/mutate.py --check-spec [SPEC...]   (or --spec F --check [--compile]): no oracle
    tools/mutate.py FILE --from OLD --to NEW TEST|--cmd C --append-to SPEC --why TEXT
    tools/mutate.py --union SPEC [OTHER...]
    tools/mutate.py --restore [--at REV]
    tools/mutate.py --self-test    the verdict rules on sample outputs (ci.sh deps)

Each mutation replaces OLD (which must occur exactly once in FILE) by NEW, runs
`tools/check.py test TEST [FILTER]`, and puts FILE back byte for byte, whatever happens
(a failure, a timeout, Ctrl-C). A spec is a JSON list of
{"file", "from", "to", "test" or "cmd", "filter" (optional), "why" (optional),
"preset" (optional), "timeout" (optional, seconds, for "cmd"), "expect" (optional)}. An
entry's "preset" overrides -p for that entry: for a behaviour one compiler has and the
default preset's lacks (Clang's frame elision on linux-clang), or a test only a cross
preset registers. `"expect": "survives"` records a mutant no test can kill (an
unreachable defensive line; its "why" says why): its survival is reported `[survives]`
and counts as a pass, and its being killed fails the run (`[KILLED, expected to
survive]`: drop the field).

Before any mutant, each distinct oracle runs once on the unmodified tree (the baseline):
if one fails, the run stops with `[BASELINE FAILS]`, since every mutant would then count
as killed. `--no-baseline` skips it (a test run green a moment ago). `--compile` builds
each mutant's file first (a `.py` file compiled; a C or C++ file's translation unit, or
for a header one that includes it, compiled from build/PRESET's compile database) and
reports a mutant that does not build `[INVALID]` in seconds, before any oracle runs; a
mutant it cannot place is `unchecked` and runs as usual. With `--check`, `--compile`
does only that.

`--check-spec` validates specs without building: every entry has "file", "from", "to"
and "test" or "cmd"; its file exists; its `from` occurs exactly once there and differs
from its `to`; its "expect" is "survives" if present; its "test" (each of a comma list)
is a ctest name its preset registers, and its "filter" is part of a TEST_CASE name in
that test's sources (both read from the CMake files by tools/cmake_tests.py; a preset it
cannot read is noted, not failed). One `[STALE]` line per problem, exit 1 on any. With
no SPEC it checks every tracked `*mutations.json` outside `plan/` (review records there
are snapshots of the code they reviewed); `ci.sh deps` runs it.

Selection, for --spec: `--since REV` runs only the entries that are not in the spec's
copy at REV (all of them when the spec did not exist then); `--only N[,N...]` the
entries at those indices (0-based, as `[STALE] SPEC#N` and each line's `#N` count);
`--match REGEX` those whose file, why, test, filter, cmd or from REGEX finds. They
combine. `--append-to SPEC` writes a single mutation's entry (with `--why`) at the end of
SPEC once it is killed, creating SPEC if needed. `--union SPEC [OTHER...]` merges specs
into SPEC: a SPEC holding git conflict markers is split into its sides, and the entries
of the later sides and of each OTHER that the first side lacks are appended to it.

`--at REV` runs the mutations in a checkout of REV (a worktree kept in build/mutate-at/,
so its build is reused; `git worktree remove` it when done), to show that a survivor
predates a change. The spec is read from this checkout; its files resolve in REV's.

`--cmd` (a spec's "cmd") makes any shell command the oracle, run from the repository
root: a Python tool's unit tests, for example
`--cmd 'python3 -m unittest -q tools/tests/test_docs_check.py'`. Its exit status is the
verdict. A mutant of a `.py` file that does not compile, a unittest run of no test
("NO TESTS RAN", "Ran 0 tests"), a run whose every test was skipped, and a run past
`--timeout` (default 300 s) are [INVALID]. Oracles run with PYTHONDONTWRITEBYTECODE set,
and the cached bytecode of a mutated `.py` file is deleted after the mutant is written
and after the restore, so neither side runs the other's `.pyc` (a same-size mutant
written in the same second matches it).

One line per mutation:
  [killed]   the test failed against the broken code: it tests the behaviour
  [SURVIVED] the test passed against the broken code: it does not (fix the test)
  [INVALID]  OLD was not found once, or the mutant did not build (choose another mutation)
The exit status is 0 only if every mutation was killed (or, marked "expect": "survives",
survived). A failure that is not the test
failing (no such test, a filter matching nothing, a skip, a timeout) is [INVALID], not
[killed]. Text that starts with `-` is given as `--from=-x`.

The original of a file being mutated is kept in build/mutate/ until it is restored;
`--restore` puts back any left by a killed process. This replaces editing the source by
hand, running the test and editing it back (review 2026-12-09: about 60 such rounds in one
session, and one leftover diff).
"""
import argparse
import glob
import json
import os
import re
import shlex
import signal
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
# VTR_MUTATE_SAVE moves it (the unit tests: a run of theirs must not restore the files of
# a real run in progress).
SAVE = os.environ.get('VTR_MUTATE_SAVE') or os.path.join(ROOT, 'build', 'mutate')
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cmake_tests  # noqa: E402  test names and sources without a configure


def saved_path(rel):
    # '%' escapes itself and '/', so every path maps back exactly.
    return os.path.join(SAVE, rel.replace('%', '%25').replace('/', '%2F') + '.orig')


def drop_bytecode(path):
    """Deletes the cached bytecode of a `.py` file (every interpreter's and level's)."""
    if path.endswith('.py'):
        stem = os.path.splitext(os.path.basename(path))[0]
        for pyc in glob.glob(os.path.join(os.path.dirname(path), '__pycache__',
                                          glob.escape(stem) + '.*.pyc')):
            os.remove(pyc)


def write_bytes(path, data):
    with open(path, 'wb') as f:
        f.write(data)
    drop_bytecode(path)


def restore_all():
    n = 0
    if os.path.isdir(SAVE):
        for f in os.listdir(SAVE):
            if f.endswith('.orig'):
                rel = f[:-5].replace('%2F', '/').replace('%25', '%')
                with open(os.path.join(SAVE, f), 'rb') as src:
                    data = src.read()
                write_bytes(os.path.join(ROOT, rel), data)
                os.remove(os.path.join(SAVE, f))
                print('restored ' + rel)
                n += 1
    return n


def oracle_env():
    return dict(os.environ, PYTHONDONTWRITEBYTECODE='1')


def run_oracle(m, preset, path, timeout):
    """(output, exit status) of the mutation's oracle: check.py's test, or its command.
    `path` is the mutated file (None for the baseline run)."""
    if m.get('cmd'):
        if path and path.endswith('.py'):
            try:
                compile(open(path, encoding='utf-8').read(), path, 'exec')
            except SyntaxError as e:
                return 'mutate: [FAIL] build: the mutant does not compile: %s\n' % e, 1
        try:
            p = subprocess.run(m['cmd'], shell=True, cwd=ROOT, capture_output=True, text=True,
                               timeout=timeout, env=oracle_env())
        except subprocess.TimeoutExpired:
            return 'check.py: timed out after %d s\n' % timeout, 124
        return p.stdout + p.stderr, p.returncode
    cmd = [sys.executable, os.path.join(ROOT, 'tools', 'check.py'), 'test', '-p', preset,
           m['test']] + ([m['filter']] if m.get('filter') else [])
    p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, env=oracle_env())
    return p.stdout + p.stderr, p.returncode


def entry_path(m):
    rel = os.path.relpath(os.path.abspath(os.path.join(ROOT, m['file'])), ROOT)
    return rel, os.path.join(ROOT, rel)


def label_of(m, index=None):
    rel = entry_path(m)[0]
    return '%s%s: %s' % ('' if index is None else '#%d ' % index, rel,
                         m.get('why') or ('%r -> %r' % (m['from'], m['to']))[:80])


def original_of(m):
    """(the file's bytes, None), or (None, why) when the mutant cannot be written: the file
    is unreadable, or `from` does not occur in it exactly once."""
    try:
        with open(entry_path(m)[1], 'rb') as f:
            original = f.read()
        n = original.decode().count(m['from'])
    except (OSError, UnicodeDecodeError) as e:
        return None, str(e)
    if n != 1:
        return None, 'the text to replace occurs %d times (must be once)' % n
    return original, None


def applicable(sel):
    """The (index, entry) pairs of `sel` whose mutant can be written; an [INVALID] line for
    each other, and how many there were."""
    keep = []
    for i, m in sel:
        why = original_of(m)[1]
        if why:
            print('[INVALID] %s: %s' % (label_of(m, i), why))
        else:
            keep.append((i, m))
    return keep, len(sel) - len(keep)


def with_mutant(m, action):
    """Runs `action(path)` with the mutant in place and restores the file after it, whatever
    happens; (result, None), or (None, why) when the mutant cannot be written."""
    rel, path = entry_path(m)
    original, why = original_of(m)
    if original is None:
        return None, why
    text = original.decode()
    os.makedirs(SAVE, exist_ok=True)
    with open(saved_path(rel), 'wb') as f:
        f.write(original)
    try:
        write_bytes(path, text.replace(m['from'], m['to']).encode())
        return action(path), None
    finally:
        write_bytes(path, original)
        os.remove(saved_path(rel))


def mutate(m, preset, timeout=300, index=None):
    label = label_of(m, index)
    got, why = with_mutant(m, lambda path: run_oracle(m, m.get('preset') or preset, path,
                                                       m.get('timeout') or timeout))
    if got is None:
        print('[INVALID] %s: %s' % (label, why))
        return 'invalid'
    verdict, why = classify(*got)
    return report(verdict, why, label, m)


def report(verdict, why, label, m):
    """Prints the mutation's line and returns its verdict: 'killed', 'survived',
    'invalid', or, for an entry marked "expect": "survives", 'expected' (it survived) or
    'unexpected' (it was killed)."""
    oracle = m.get('cmd') or m.get('test')
    expected = m.get('expect') == 'survives'
    if verdict == 'invalid':
        print('[INVALID] %s: %s' % (label, why))
    elif verdict == 'survived' and expected:
        print('[survives] %s: expected (%s still passes)' % (label, oracle))
        return 'expected'
    elif verdict == 'survived':
        print('[SURVIVED] %s: %s still passes' % (label, oracle))
    elif expected:
        print('[KILLED, expected to survive] %s: %s fails now; drop "expect"' % (label, oracle))
        return 'unexpected'
    else:
        print('[killed] %s' % label)
    return verdict


# ---- the baseline ----------------------------------------------------------------------

def oracle_key(m, preset, timeout):
    if m.get('cmd'):
        return ('cmd', m['cmd'], m.get('timeout') or timeout)
    return ('test', m['test'], m.get('filter') or '', m.get('preset') or preset)


def baseline(muts, preset, timeout):
    """Runs each distinct oracle of `muts` once on the unmodified tree; prints a line for
    each that does not pass, and returns how many did not."""
    seen, bad = {}, 0
    for m in muts:
        key = oracle_key(m, preset, timeout)
        if key in seen:
            continue
        out, status = run_oracle(m, m.get('preset') or preset, None,
                                 m.get('timeout') or timeout)
        verdict, why = classify(out, status)
        seen[key] = verdict
        if verdict != 'survived':
            bad += 1
            tail = ' | '.join(l.strip() for l in out.strip().splitlines()[-3:])
            print('[BASELINE FAILS] %s: %s on the unmodified tree%s' % (
                m.get('cmd') or m['test'] + (' "%s"' % m['filter'] if m.get('filter') else ''),
                why or 'it fails', (': ' + tail[:300]) if tail else ''))
    print('mutate: baseline: %d oracle(s), %d fail on the unmodified tree' % (len(seen), bad))
    return bad


# ---- the compile pre-pass --------------------------------------------------------------

CXX_SUFFIXES = ('.cpp', '.cc', '.cxx', '.c', '.S')
HEADER_SUFFIXES = ('.hpp', '.h', '.hh', '.inc', '.ipp')


def parse_ninja_deps(text):
    """{object path: [dependency paths]} from `ninja -t deps` output."""
    out, cur = {}, None
    for line in text.splitlines():
        if line and not line[0].isspace():
            cur = line.split(':', 1)[0]
            out[cur] = []
        elif line.strip() and cur is not None:
            out[cur].append(line.strip())
    return out


class CompileDb:
    """A preset's compile database, and which translation units include each header."""

    def __init__(self, build_dir):
        self.dir = build_dir
        try:
            with open(os.path.join(build_dir, 'compile_commands.json')) as f:
                self.units = json.load(f)
        except (OSError, ValueError):
            self.units = []
        self._deps = None

    def deps(self):
        if self._deps is None:
            self._deps = {}
            if os.path.exists(os.path.join(self.dir, '.ninja_deps')):
                p = subprocess.run(['ninja', '-C', self.dir, '-t', 'deps'],
                                   capture_output=True, text=True)
                for obj, ds in parse_ninja_deps(p.stdout).items():
                    self._deps[os.path.normpath(os.path.join(self.dir, obj))] = {
                        os.path.normpath(os.path.join(self.dir, d)) for d in ds}
        return self._deps

    def unit_for(self, path, test=None):
        """The compile entry that builds `path`, or for a header, one that includes it
        (ninja's recorded dependencies, else a direct #include), preferring `test`'s
        objects; None when there is none."""
        path = os.path.normpath(path)
        mine = [u for u in self.units if os.path.normpath(u['file']) == path]
        if not mine and path.endswith(HEADER_SUFFIXES):
            deps = self.deps()
            mine = [u for u in self.units if path in deps.get(self.output(u), ())]
            if not mine:
                key = path.split('/include/', 1)[1] if '/include/' in path else \
                    os.path.basename(path)
                rx = re.compile(r'^\s*#\s*include\s*[<"](?:[^">]*/)?%s[">]' % re.escape(key),
                                re.M)
                mine = [u for u in self.units if self.includes(u['file'], rx)]
        if test:
            mine.sort(key=lambda u: '/%s.dir/' % test not in self.output(u))
        return mine[0] if mine else None

    def output(self, u):
        return os.path.normpath(os.path.join(u['directory'], u.get('output', '')))

    @staticmethod
    def includes(path, rx):
        try:
            with open(path, errors='replace') as f:
                return rx.search(f.read()) is not None
        except OSError:
            return False


def syntax_command(unit):
    """The unit's compile command, writing its object to /dev/null and no dependency file."""
    words = shlex.split(unit['command']) if 'command' in unit else list(unit['arguments'])
    out, it = [], iter(words)
    for w in it:
        if w in ('-o', '-MF', '-MT', '-MQ'):
            next(it, None)
            if w == '-o':
                out += ['-o', os.devnull]
        elif w not in ('-MD', '-MMD'):
            out.append(w)
    return out


def compile_check(path, db, test=None):
    """('built' | 'invalid' | 'unchecked', why) for the mutated file at `path`."""
    if path.endswith('.py'):
        try:
            compile(open(path, encoding='utf-8').read(), path, 'exec')
        except SyntaxError as e:
            return 'invalid', 'the mutant does not compile: %s' % e
        return 'built', ''
    if not path.endswith(CXX_SUFFIXES + HEADER_SUFFIXES) or db is None:
        return 'unchecked', 'no compiler for this file'
    unit = db.unit_for(path, test)
    if unit is None:
        return 'unchecked', 'no translation unit in the compile database builds it'
    try:
        p = subprocess.run(syntax_command(unit), cwd=unit['directory'], capture_output=True,
                           text=True, timeout=600)
    except subprocess.TimeoutExpired:
        return 'unchecked', 'its compile timed out'
    if p.returncode != 0:
        errs = [l.replace(ROOT + '/', '') for l in (p.stderr + p.stdout).splitlines()
                if 'error:' in l][:2]
        return 'invalid', 'the mutant does not build (%s): %s' % (
            os.path.basename(unit['file']), ' | '.join(e.strip()[:160] for e in errs))
    return 'built', ''


def compile_pass(muts, preset):
    """Compiles each mutant of `muts` ((index, entry) pairs); prints a line for each that
    does not build, and returns the pairs that did or could not be checked, and the
    number that did not build."""
    dbs, keep, invalid, unchecked = {}, [], 0, 0
    for i, m in muts:
        p = m.get('preset') or preset
        if p not in dbs:
            dbs[p] = CompileDb(os.path.join(ROOT, 'build', p))
        got, why = with_mutant(m, lambda path: compile_check(path, dbs[p], m.get('test')))
        verdict, detail = got if got else ('invalid', why)
        if verdict == 'invalid':
            print('[INVALID] %s: %s' % (label_of(m, i), detail))
            invalid += 1
            continue
        unchecked += verdict == 'unchecked'
        keep.append((i, m))
    print('mutate: compile: %d mutant(s), %d built, %d did not, %d unchecked' % (
        len(muts), len(muts) - invalid - unchecked, invalid, unchecked))
    return keep, invalid


# ---- specs -----------------------------------------------------------------------------

def spec_problems(spec, entries, root=ROOT, tests=None):
    """One line per problem in `entries` (a spec's parsed list), found without building.
    `tests(preset)` gives {ctest name: sources or None} for a preset (None: unreadable,
    the test and filter go unchecked); without it they are not checked."""
    if not isinstance(entries, list):
        return ['[STALE] %s: not a JSON list' % spec]
    out = []
    for i, m in enumerate(entries):
        where = '%s#%d' % (spec, i)

        def bad(why):
            out.append('[STALE] %s (%s): %s' % (where, m.get('file') if isinstance(m, dict)
                                                 else '?', why))
        if not isinstance(m, dict):
            bad('not an object')
            continue
        missing = [k for k in ('file', 'from', 'to') if not isinstance(m.get(k), str)]
        if missing:
            bad('no %s' % ', '.join('"%s"' % k for k in missing))
            continue
        if not m.get('test') and not m.get('cmd'):
            bad('neither "test" nor "cmd"')
        if 'expect' in m and m['expect'] != 'survives':
            bad('"expect" is %r; the only value is "survives"' % (m['expect'],))
        if m['from'] == m['to']:
            bad('"from" and "to" are the same')
        if m.get('test') and not m.get('cmd') and tests:
            for why in test_problems(m, tests, root):
                bad(why)
        try:
            text = read_text(os.path.join(root, m['file']))
        except (OSError, UnicodeDecodeError) as e:
            bad('cannot read the file: %s' % e.__class__.__name__)
            continue
        n = text.count(m['from'])
        if n != 1:
            bad('"from" occurs %d times (must be once): %r' % (n, m['from'][:60]))
    return out


def test_problems(m, tests, root=ROOT):
    """The problems of an entry's "test" and "filter" against the preset's ctest names."""
    preset = m.get('preset') or 'linux-gcc'
    known = tests(preset)
    if known is None:
        return []
    names = [n for n in m['test'].split(',') if n]
    out = ['"test" %r is not a ctest name in %s' % (n, preset) for n in names
           if n not in known]
    flt = m.get('filter')
    if not flt or out:
        return out
    if len(names) != 1:
        return ['a "filter" applies to one test, not %d' % len(names)]
    sources = known[names[0]]
    if sources is None:
        return ['a "filter" on %s, which is not a harness test binary' % names[0]]
    cases = []
    for f in sources:
        try:
            cases += [c for _, c in cmake_tests.case_names(read_text(os.path.join(root, f)))]
        except (OSError, UnicodeDecodeError):
            pass
    if cases and not any(flt in c for c in cases):
        out.append('"filter" %r is in no TEST_CASE name of %s' % (flt[:60], names[0]))
    return out


def ctest_tables():
    """tests(preset) for spec_problems: tools/cmake_tests.py's reading, once per preset."""
    cache = {}

    def tests(preset):
        if preset not in cache:
            try:
                cache[preset] = cmake_tests.test_sources(preset, ROOT)
            except (cmake_tests.Unsupported, OSError, ValueError, KeyError, IndexError) as e:
                print('mutate: check-spec: tests of %s unchecked (tools/cmake_tests.py: %s)'
                      % (preset, str(e)[:120]))
                cache[preset] = None
        return cache[preset]
    return tests


def read_text(path):
    with open(path, encoding='utf-8') as f:
        return f.read()


def tracked_specs(root=ROOT):
    """Every tracked `*mutations.json` outside plan/."""
    p = subprocess.run(['git', 'ls-files', '*mutations.json'], cwd=root,
                       capture_output=True, text=True, check=True)
    return [f for f in p.stdout.split() if not f.startswith('plan/')]


def check_specs(specs, root=ROOT, tests=None):
    """Validates each spec; prints its problems and one summary line. 0 if none."""
    problems, count = [], 0
    for spec in specs:
        try:
            entries = json.loads(read_text(os.path.join(root, spec)))
        except (OSError, ValueError) as e:
            problems.append('[STALE] %s: cannot be read as JSON: %s' % (spec, e))
            continue
        count += len(entries) if isinstance(entries, list) else 0
        problems += spec_problems(spec, entries, root, tests)
    for p in problems:
        print(p)
    print('mutate: check-spec: %d spec(s), %d entries, %d problem(s)'
          % (len(specs), count, len(problems)))
    return 1 if problems else 0


def entries_since(spec, entries, rev, root=ROOT):
    """The entries of `spec` not in its copy at `rev` (every one if it had none)."""
    rel = os.path.relpath(os.path.abspath(spec), root)
    p = subprocess.run(['git', 'show', '%s:%s' % (rev, rel)], cwd=root, capture_output=True,
                       text=True)
    return new_entries(entries, p.stdout if p.returncode == 0 else None)


def new_entries(entries, old_text):
    """The entries not in `old_text` (a spec's earlier JSON, or None when it had none)."""
    try:
        old = json.loads(old_text) if old_text is not None else []
    except ValueError:
        old = []
    return [m for m in entries if m not in old]


def select(entries, only=None, match=None, keep=None):
    """(index, entry) of the entries at the indices `only` (or all), that `match` (a
    compiled regex) finds in a field of, and that are in `keep` (or all)."""
    fields = ('file', 'why', 'test', 'filter', 'cmd', 'from')
    out = []
    for i, m in enumerate(entries):
        if only is not None and i not in only:
            continue
        if match and not any(match.search(str(m.get(k, ''))) for k in fields):
            continue
        if keep is not None and m not in keep:
            continue
        out.append((i, m))
    return out


def appended(text, entry):
    """`text` (a spec's JSON list) with `entry` as its last element on one line, the rest
    of the text untouched; None if the entry is already there."""
    if entry in json.loads(text):
        return None
    end = text.rindex(']')
    head = text[:end].rstrip()
    sep = '' if head.endswith('[') else ','
    return head + sep + '\n ' + json.dumps(entry, ensure_ascii=False) + '\n' + text[end:]


def append_entry(spec, entry):
    """Writes `entry` as the last element of the JSON list in `spec` (one line, the rest of
    the file untouched), or creates `spec` holding it. False if it is already there."""
    text = read_text(spec) if os.path.exists(spec) else '[\n]\n'
    new = appended(text, entry)
    if new is None:
        return False
    with open(spec, 'w', encoding='utf-8') as f:
        f.write(new)
    return True


CONFLICT = re.compile(r'^(<{7}|\|{7}|={7}|>{7})(?: .*)?$')


def conflict_sides(text):
    """The whole texts of each side of a file holding git conflict markers (a diff3 base
    section dropped), or [text] when it holds none."""
    sides, state = ['', ''], None  # state: None common, 0 ours, 'base', 1 theirs
    found = False
    for line in text.splitlines(keepends=True):
        m = CONFLICT.match(line.rstrip('\n'))
        if m:
            found = True
            state = {'<': 0, '|': 'base', '=': 1, '>': None}[m.group(1)[0]]
            continue
        if state is None:
            sides = [s + line for s in sides]
        elif state != 'base':
            sides[state] += line
    return sides if found else [text]


def union(spec, others):
    """Merges into `spec` the entries of its conflict's later sides and of `others` that its
    first side lacks; returns the number added."""
    sides = conflict_sides(read_text(spec))
    texts = sides[1:] + [read_text(o) for o in others]
    result, added = sides[0], 0
    json.loads(result)  # the first side must parse
    for t in texts:
        for e in json.loads(t):
            new = appended(result, e)
            if new is not None:
                result, added = new, added + 1
    with open(spec, 'w', encoding='utf-8') as f:
        f.write(result)
    return added


# ---- the verdicts ----------------------------------------------------------------------

# A failure that is not the test failing proves nothing about the test. A timeout is
# check.py's own (`check.py: timed out after N s`) or ctest's (`***Timeout`): a test's
# output may say "timed out after" itself (curl's "Operation timed out after 5002
# milliseconds" in a test that fails through it; review M4RR-7), which is a failed check.
INVALID_MARKERS = (('no ctest test named', 'no such test'),
                   ('FILTER only applies', 'FILTER on a script test'),
                   ('FILTER applies to one', 'FILTER with several tests'),
                   ('no test case ran', 'the filter matches no test case'),
                   ('SKIPPED', 'the test skipped'),
                   ('check.py: timed out after', 'the run timed out (a hang is not a failed check)'),
                   ('***Timeout', 'the run timed out (a hang is not a failed check)'),
                   # A --cmd oracle that is a unittest run.
                   ('NO TESTS RAN', 'the command ran no test'))
# check.py's `[FAIL] build linux-gcc`, not ci.sh's `[FAIL] build-test P` in a test's output.
BUILD_FAILED = re.compile(r'\[FAIL\] (build|configure)(?![-\w])')
UNITTEST_RAN = re.compile(r'^Ran (\d+) tests? in ', re.M)
UNITTEST_SKIPPED = re.compile(r'\bskipped=(\d+)')


def classify(out, returncode):
    """('killed' | 'survived' | 'invalid', why) for check.py's (or a --cmd command's)
    output and exit status."""
    if BUILD_FAILED.search(out):
        return 'invalid', 'the mutant did not build'
    for marker, why in INVALID_MARKERS:
        if marker in out:
            return 'invalid', why
    ran = UNITTEST_RAN.search(out)
    if ran:
        skipped = UNITTEST_SKIPPED.search(out[ran.end():])
        if int(ran.group(1)) == 0:
            return 'invalid', 'the command ran no test'
        if skipped and int(skipped.group(1)) >= int(ran.group(1)):
            return 'invalid', 'every test the command ran was skipped'
    if returncode == 0:
        return 'survived', ''
    return 'killed', ''


def self_test():
    cases = [
        # M4RR-7: a composition test that fails through curl's own timeout is killed.
        ('[FAIL] test linux-gcc m1_linux_tap_https (32.0 s)\n    M1 FAILED: curl '
         'http://192.168.100.77/: curl: (28) Operation timed out after 5002 milliseconds\n', 1,
         'killed'),
        ('[FAIL] test linux-gcc x (60.0 s)\n    check.py: timed out after 60 s\n', 124, 'invalid'),
        ('1/1 Test #7: m1_sim ......***Timeout 900.01 sec\n', 8, 'invalid'),
        ('[FAIL] build linux-gcc (3.0 s)\n', 1, 'invalid'),
        ('[FAIL] configure linux-gcc (3.0 s)\n', 1, 'invalid'),
        # A unittest oracle whose assertion quotes ci.sh's stage line: the test failed.
        ("F\nAssertionError: 'ci: [FAIL] build-test b' not found\n---\nRan 1 test in 0.1s\n"
         '\nFAILED (failures=1)\n', 1, 'killed'),
        ('[FAIL] test linux-gcc x: every matching case was SKIPPED\n', 1, 'invalid'),
        ('[ok] test linux-gcc x (1.0 s)\n', 0, 'survived'),
        ('[FAIL] test linux-gcc x (1.0 s)\n    a.cpp:3: check failed\n', 1, 'killed'),
        # --cmd oracles: a unittest run.
        ('F.\nFAIL: test_x\n---\nRan 2 tests in 0.01s\n\nFAILED (failures=1)\n', 1, 'killed'),
        ('..\n---\nRan 2 tests in 0.01s\n\nOK\n', 0, 'survived'),
        ('---\nRan 0 tests in 0.000s\n\nNO TESTS RAN\n', 5, 'invalid'),
        ('ss\n---\nRan 2 tests in 0.00s\n\nOK (skipped=2)\n', 0, 'invalid'),
        ('s.\n---\nRan 2 tests in 0.00s\n\nOK (skipped=1)\n', 0, 'survived'),
        ('mutate: [FAIL] build: the mutant does not compile: x\n', 1, 'invalid'),
        ('check.py: timed out after 300 s\n', 124, 'invalid'),
    ]
    bad = 0
    for out, rc, want in cases:
        got = classify(out, rc)[0]
        if got != want:
            print('mutate self-test: %r (status %d): %s, expected %s' % (out[:70], rc, got, want))
            bad += 1
    print('mutate self-test: %d of %d cases ok' % (len(cases) - bad, len(cases)))
    return 1 if bad else 0


# ---- the command line ------------------------------------------------------------------

def checkout_at(rev):
    """The root of a worktree of this repository at `rev` (a commit), made once and kept
    in build/mutate-at/<commit> so its build tree is reused."""
    sha = subprocess.run(['git', 'rev-parse', '--verify', '-q', rev + '^{commit}'], cwd=ROOT,
                         capture_output=True, text=True).stdout.strip()
    if not sha:
        return None
    path = os.path.join(ROOT, 'build', 'mutate-at', sha[:12])
    if not os.path.isdir(path):
        subprocess.run(['git', 'worktree', 'add', '--detach', '-q', path, sha], cwd=ROOT,
                       check=True, capture_output=True)
        print('mutate: made a worktree of %s at %s' % (rev, os.path.relpath(path, ROOT)))
    return path


def parse_args():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    ap.add_argument('file', nargs='?')
    ap.add_argument('test', nargs='?')
    ap.add_argument('filter', nargs='?')
    ap.add_argument('--from', dest='old')
    ap.add_argument('--to', dest='new')
    ap.add_argument('--spec')
    ap.add_argument('--check', action='store_true',
                    help='with --spec: validate the spec without building')
    ap.add_argument('--check-spec', nargs='*', metavar='SPEC',
                    help='validate specs without building (default: every tracked one)')
    ap.add_argument('--since', metavar='REV', help='with --spec: only entries added since REV')
    ap.add_argument('--only', metavar='N[,N...]', help='with --spec: only these entries')
    ap.add_argument('--match', metavar='REGEX', help='with --spec: only entries it finds')
    ap.add_argument('--compile', action='store_true',
                    help='build every mutant first; with --check, only that')
    ap.add_argument('--no-baseline', action='store_true',
                    help='skip running each oracle on the unmodified tree first')
    ap.add_argument('--at', metavar='REV', help='run in a worktree of REV')
    ap.add_argument('--append-to', metavar='SPEC',
                    help='write a single killed mutation into SPEC (needs --why)')
    ap.add_argument('--why', help="the entry's why, for --append-to")
    ap.add_argument('--union', nargs='+', metavar='SPEC',
                    help='merge the other specs (and conflict sides) into the first')
    ap.add_argument('--cmd', help='a shell command as the oracle, in place of TEST')
    ap.add_argument('--timeout', type=int, default=300, help='seconds, for --cmd')
    ap.add_argument('--restore', action='store_true')
    ap.add_argument('--self-test', action='store_true')
    ap.add_argument('-p', '--preset', default='linux-gcc')
    return ap, ap.parse_intermixed_args()  # FILE --from A --to B TEST: positionals around


def load_selection(ap, a):
    """(index, entry) pairs to run, from --spec and its selectors or a single mutation."""
    if (a.only or a.match or a.since) and not a.spec:
        ap.error('--since, --only and --match need --spec')
    if a.spec:
        muts = json.loads(read_text(a.spec))
        for m in muts:
            if not m.get('test') and not m.get('cmd'):
                ap.error('%s: a mutation of %s has neither "test" nor "cmd"'
                         % (a.spec, m.get('file')))
        keep = only = match = None
        if a.since:
            if subprocess.run(['git', 'rev-parse', '--verify', '-q', a.since + '^{commit}'],
                              cwd=ROOT, capture_output=True).returncode != 0:
                ap.error('--since: %s is not a commit' % a.since)
            keep = entries_since(a.spec, muts, a.since)
            print('mutate: %d entr%s added since %s' % (len(keep), 'y' if len(keep) == 1
                                                        else 'ies', a.since))
        if a.only:
            try:
                only = {int(x) for x in a.only.split(',') if x}
            except ValueError:
                ap.error('--only takes entry indices: %s' % a.only)
            if any(not 0 <= i < len(muts) for i in only):
                ap.error('--only: %s has entries 0 to %d' % (a.spec, len(muts) - 1))
        if a.match:
            try:
                match = re.compile(a.match)
            except re.error as e:
                ap.error('--match: %s' % e)
        sel = select(muts, only, match, keep)
        if a.only or a.match:
            print('mutate: %d of %d entries selected' % (len(sel), len(muts)))
        return sel
    if a.file and a.cmd and a.old is not None and a.new is not None and not a.test:
        return [(None, {'file': a.file, 'from': a.old, 'to': a.new, 'cmd': a.cmd})]
    if a.file and a.test and not a.cmd and a.old is not None and a.new is not None:
        m = {'file': a.file, 'from': a.old, 'to': a.new, 'test': a.test}
        if a.filter:
            m['filter'] = a.filter
        return [(None, m)]
    ap.error('give FILE --from OLD --to NEW TEST [FILTER], FILE --from OLD --to NEW '
             "--cmd 'COMMAND', or --spec")


def main():
    global ROOT, SAVE
    ap, a = parse_args()
    if a.self_test:
        return self_test()
    if a.union:
        n = union(a.union[0], a.union[1:])
        print('mutate: union: %d entr%s added to %s' % (n, 'y' if n == 1 else 'ies',
                                                         a.union[0]))
        return 0
    if a.check_spec is not None:
        return check_specs(a.check_spec or tracked_specs(), tests=ctest_tables())
    if a.check and not a.spec:
        ap.error('--check needs --spec')
    checked = 0
    if a.check:
        checked = check_specs([os.path.relpath(os.path.abspath(a.spec), ROOT)],
                              tests=ctest_tables())
        if not a.compile:
            return checked
    if a.append_to and (a.spec or not a.why):
        ap.error('--append-to takes a single mutation (not --spec) and --why')
    if a.at:
        if a.append_to:
            ap.error('--append-to records what this checkout kills, not --at')
        at = checkout_at(a.at)
        if at is None:
            ap.error('--at: %s is not a commit' % a.at)
        if a.spec:
            a.spec = os.path.abspath(a.spec)
        if a.file and os.path.isabs(a.file):
            a.file = os.path.relpath(a.file, ROOT)
        ROOT, SAVE = at, os.path.join(at, 'build', 'mutate')
    if a.restore:
        print('%d file(s) restored' % restore_all())
        return 0
    sel = load_selection(ap, a)
    if restore_all():
        print('(originals left by an interrupted run were restored first)')
    # A signal ends the run through the finally clauses, which restore the file.
    for s in (signal.SIGTERM, signal.SIGHUP):
        signal.signal(s, lambda *_: sys.exit(130))
    sel, early = applicable(sel)
    if a.compile:
        sel, broken = compile_pass(sel, a.preset)
        early += broken
        if a.check:
            return 1 if early or checked else 0
    if sel and not a.no_baseline and baseline([m for _, m in sel], a.preset, a.timeout):
        print('mutate: refused: an oracle fails without any mutation, so every mutant '
              'would count as killed (fix it, or --no-baseline if it is known)')
        return 1
    results = ['invalid'] * early
    for i, m in sel:
        results.append(mutate(m, a.preset, a.timeout, i))
        sys.stdout.flush()
    if a.append_to and results == ['killed']:
        m = sel[0][1]
        m = dict(m, file=os.path.relpath(os.path.abspath(os.path.join(ROOT, m['file'])),
                                         ROOT), why=a.why)
        if append_entry(a.append_to, m):
            print('mutate: appended to %s' % a.append_to)
        else:
            print('mutate: %s already holds this entry' % a.append_to)
    elif a.append_to:
        print('mutate: not appended to %s: the mutation was not killed' % a.append_to)
    return summarize(results)


def summarize(results):
    """Prints the run's summary line; 0 when every entry passed."""
    killed = results.count('killed')
    passed = killed + results.count('expected')
    extra = ''
    if passed != len(results):
        extra = ' (%d survived, %d invalid, %d killed but expected to survive)' % (
            results.count('survived'), results.count('invalid'), results.count('unexpected'))
    expected = results.count('expected')
    print('mutate: %d of %d killed%s%s' % (killed, len(results),
                                           ', %d expected survivor(s)' % expected
                                           if expected else '', extra))
    return 0 if passed == len(results) else 1


if __name__ == '__main__':
    sys.exit(main())

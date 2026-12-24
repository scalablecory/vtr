"""The compile pre-pass: each mutant's file built alone (a `.py` file compiled; a C or C++
file's translation unit, or for a header one that includes it, from a preset's compile
database) before any oracle runs."""
import concurrent.futures
import json
import os
import re
import shlex
import subprocess
import time

from . import apply
from . import contain
from . import verdicts

CXX_SUFFIXES = ('.cpp', '.cc', '.cxx', '.c', '.S')
HEADER_SUFFIXES = ('.hpp', '.h', '.hh', '.inc', '.ipp')
# How many of a header mutant's units compile at once.
PARALLEL_UNITS = 4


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
            mine.sort(key=lambda u: not self.of_test(u, test))
        return mine[0] if mine else None

    def units_for(self, path, test=None):
        """The compile entries a mutant of `path` is checked through: unit_for's, and for a
        header every other unit of `test`'s that includes it, since a template body may be
        instantiated in only one of them. Empty when there is none."""
        first = self.unit_for(path, test)
        if first is None or not test:
            return [first] if first else []
        path = os.path.normpath(path)
        deps = self.deps()
        return [first] + [u for u in self.units if u is not first and self.of_test(u, test)
                          and path in deps.get(self.output(u), ())]

    def of_test(self, u, test):
        return '/%s.dir/' % test in self.output(u)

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


def compile_check(path, db, test=None, root=None):
    """('built' | 'invalid' | 'unchecked', why) for the mutated file at `path`; paths
    under `root` are shown relative to it."""
    if path.endswith('.py'):
        with open(path, encoding='utf-8') as f:
            source = f.read()
        try:
            compile(source, path, 'exec')
        except SyntaxError as e:
            return 'invalid', 'the mutant does not compile: %s' % e
        return 'built', ''
    if not path.endswith(CXX_SUFFIXES + HEADER_SUFFIXES) or db is None:
        return 'unchecked', 'no compiler for this file'
    units = db.units_for(path, test)
    if not units:
        return 'unchecked', 'no translation unit in the compile database builds it'
    def one(unit):
        try:
            return contain.run(syntax_command(unit), 600, cwd=unit['directory'])
        except subprocess.TimeoutExpired:
            return None
    # A header's units side by side, a few at a time (the machine is shared).
    with concurrent.futures.ThreadPoolExecutor(min(len(units), PARALLEL_UNITS)) as pool:
        done = list(pool.map(one, units))
    for unit, p in zip(units, done):
        if p is None:
            return 'unchecked', 'its compile timed out'
        if p.returncode != 0:
            errs = [l.replace(root + '/', '') if root else l
                    for l in (p.stderr + p.stdout).splitlines() if 'error:' in l][:2]
            return 'invalid', 'the mutant does not build (%s): %s' % (
                os.path.basename(unit['file']), ' | '.join(e.strip()[:160] for e in errs))
    return 'built', ''


def compile_pass(muts, preset, tree, dbs=None, log=None, book=verdicts.NoBook()):
    """Compiles each mutant of `muts` ((index, entry) pairs); prints a line for each that
    does not build, and returns the pairs that did or could not be checked, and the
    number that did not build. `dbs` ({preset: CompileDb}) keeps the databases read for the
    next call (another spec's); `log` (a times.Recorder) gets each mutant's time, `book` (a
    verdicts.Book) those that do not build."""
    dbs = {} if dbs is None else dbs
    keep, invalid, unchecked = [], 0, 0
    for i, m in muts:
        p = m.get('preset') or preset
        if p not in dbs:
            dbs[p] = CompileDb(os.path.join(tree.root, 'build', p))
        start = time.monotonic()
        got, why = apply.with_mutant(m, tree, lambda path: compile_check(
            path, dbs[p], m.get('test'), tree.root))
        verdict, detail = got if got else ('invalid', why)
        if got and verdict == 'invalid' and not m['file'].endswith('.py'):
            # The unit may not build unmutated either (a generated header not yet made, a
            # stale database): then the pass knows nothing, and the oracle's build decides.
            path = apply.entry_path(m, tree.root)[1]
            if compile_check(path, dbs[p], m.get('test'), tree.root)[0] == 'invalid':
                verdict = 'unchecked'
        if log:
            log.compile(m, time.monotonic() - start)
        if verdict == 'invalid':
            print('[INVALID] %s: %s' % (apply.label_of(m, tree.root, i), detail))
            book.add(m, 'invalid', detail)
            invalid += 1
            continue
        unchecked += verdict == 'unchecked'
        keep.append((i, m))
    print('mutate: compile: %d mutant(s), %d built, %d did not, %d unchecked' % (
        len(muts), len(muts) - invalid - unchecked, invalid, unchecked))
    return keep, invalid

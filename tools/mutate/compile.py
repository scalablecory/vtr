"""The compile pre-pass: each mutant's file built alone (a `.py` file compiled; a C or C++
file's translation unit, or for a header one that includes it, from a preset's compile
database) before any oracle runs.

Two things make it cheap. A unit that the build compiles through ccache is compiled here by
the build's own command, so its object is in the cache when the oracle builds the same mutant
a moment later, and in every later run of the entry at the same code: each mutant is compiled
once, not twice. And several mutants compile at the same time (JOBS), each shown to its own
compiler alone at the file's own path (shown.py), while the file in the checkout stays as it
is. The oracles still run one after another, on the mutant written into the file: no verdict
depends on any of this. Where the machine has no such namespaces the pass writes each mutant
into the file in turn; without ccache it compiles for the errors alone.

Before a run the pass has LIMIT seconds: a header that six files of its test include is six
compiles a mutant, and 58 such entries once took 12 minutes before the first oracle, which is
also where the run's own limit is looked at. What it does not reach the oracles' builds compile,
so nothing is lost but that a mutant that does not build is named late."""
import concurrent.futures
import contextlib
import json
import os
import re
import shlex
import subprocess
import sys
import tempfile
import time

from . import apply
from . import contain
from . import shown
from . import verdicts

CXX_SUFFIXES = ('.cpp', '.cc', '.cxx', '.c', '.S')
HEADER_SUFFIXES = ('.hpp', '.h', '.hh', '.inc', '.ipp')
# How many compilers run at once (the machine is shared).
JOBS = 4
COMPILE_LIMIT = 600  # seconds
LIMIT = 180  # seconds that the passes before a run have in all
TIMED_OUT = 'its compile timed out'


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
        self._cached, self._units = {}, {}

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
        if (path, test) not in self._units:
            self._units[path, test] = self.find_units(path, test)
        return self._units[path, test]

    def find_units(self, path, test):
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

    def cached_command(self, unit):
        """The words with which ninja compiles the unit, when they go through ccache; else
        None. The compile database leaves out the options for the dependency file, and without
        them the object would be under another key."""
        name = self.output(unit)
        if name not in self._cached:
            words = []
            try:
                p = subprocess.run(['ninja', '-C', self.dir, '-t', 'commands', '-s',
                                    os.path.relpath(name, self.dir)], capture_output=True,
                                   text=True)
                if p.returncode == 0:
                    words = shlex.split(p.stdout)
            except (OSError, ValueError):
                pass
            one = '-o' in words and '-c' in words and not {'&&', '||', ';', '|'} & set(words)
            through = one and 'ccache' in map(os.path.basename, words)
            self._cached[name] = words if through else None
        return self._cached[name]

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


def compile_command(unit, db, out):
    """The words that compile the unit for the pass: the build's own when they fill its cache,
    writing `out`.o and `out`.d in place of the build's files; else syntax_command's."""
    words = db.cached_command(unit)
    if words is None:
        return syntax_command(unit)
    words = list(words)
    for option, suffix in (('-o', '.o'), ('-MF', '.d')):
        if option in words:
            words[words.index(option) + 1] = out + suffix
    return words


class Pool:
    """The compilers of a pass, at most `jobs` at once, on threads. `scratch` is a directory
    for what they write; `side` says whether a mutant can be shown to one alone (shown.py). None
    runs after `until`, on time.monotonic's clock: one that does, or would start then, counts as
    timed out."""

    def __init__(self, scratch, jobs=JOBS, until=float('inf')):
        self.scratch, self.count, self.until = scratch, 0, until
        self.side = shown.works(scratch)
        self.threads = concurrent.futures.ThreadPoolExecutor(jobs)

    def __enter__(self):
        return self

    def __exit__(self, kind, *_):
        # A run that is stopped starts none of those that wait.
        self.threads.shutdown(cancel_futures=kind is not None)

    def name(self):
        """A path of its own in the scratch directory."""
        self.count += 1
        return os.path.join(self.scratch, str(self.count))

    def start(self, unit, db, path, mutant):
        """Compiles the unit, with the file `mutant` shown at `path` unless it is None: a future
        of (the CompletedProcess, or None at the time limit; the seconds it took)."""
        out = self.name()
        cmd = compile_command(unit, db, out)
        if mutant:
            cmd = shown.command(path, mutant, cmd)
        return self.threads.submit(self.run, cmd, unit['directory'], out)

    def run(self, cmd, cwd, out):
        began, p = time.monotonic(), None
        with contextlib.suppress(subprocess.TimeoutExpired):
            if began < self.until:
                p = contain.run(cmd, min(COMPILE_LIMIT, self.until - began), cwd=cwd)
        for path in (out + '.o', out + '.d'):
            if os.path.exists(path):
                os.remove(path)
        return p, time.monotonic() - began


class Check:
    """The compile of the file at `path` with the content `source` (bytes), begun when this is
    made. `mutant` names a file with that content for the compilers to find at `path`; without
    it the file itself has to hold it until verdict() has returned."""

    def __init__(self, path, source, db, test, pool, mutant=None):
        self.units, self.running, self.known, self.seconds = [], [], ('built', ''), 0.0
        if path.endswith('.py'):
            try:
                compile(source, path, 'exec')
            except (SyntaxError, ValueError) as e:
                self.known = 'invalid', 'the mutant does not compile: %s' % e
        elif not path.endswith(CXX_SUFFIXES + HEADER_SUFFIXES) or db is None:
            self.known = 'unchecked', 'no compiler for this file'
        else:
            self.units = db.units_for(path, test)
            if not self.units:
                self.known = 'unchecked', 'no translation unit in the compile database builds it'
            self.running = [pool.start(u, db, path, mutant) for u in self.units]

    def verdict(self, root=None):
        """('built' | 'invalid' | 'unchecked', why), once its compilers have ended (they ran
        `seconds` in all); paths under `root` are shown relative to it."""
        done = [f.result() for f in self.running]
        self.seconds = sum(seconds for _, seconds in done)
        for unit, (p, _) in zip(self.units, done):
            if p is None:
                return 'unchecked', TIMED_OUT
            if p.returncode == shown.NOT_SHOWN:
                return 'unchecked', p.stderr.strip()
            if p.returncode != 0:
                errs = [l.replace(root + '/', '') if root else l
                        for l in (p.stderr + p.stdout).splitlines() if 'error:' in l][:2]
                return 'invalid', 'the mutant does not build (%s): %s' % (
                    os.path.basename(unit['file']), ' | '.join(e.strip()[:160] for e in errs))
        return self.known


def compile_check(path, db, test=None, root=None, pool=None):
    """Check's verdict on the file at `path` as it is now."""
    with open(path, 'rb') as f:
        source = f.read()
    if pool:
        return Check(path, source, db, test, pool).verdict(root)
    with tempfile.TemporaryDirectory() as d, Pool(d) as own:
        return Check(path, source, db, test, own).verdict(root)


def judged(muts, tree, db_of, pool):
    """For each (index, entry) of `muts`, in order: the entry's verdict and its reason, and the
    seconds it took. Where a mutant can be shown to a compiler alone, all are begun at once."""
    if not pool.side:
        for _, m in muts:
            began = time.monotonic()
            got, why = apply.with_mutant(m, tree, lambda path, m=m: compile_check(
                path, db_of(m), m.get('test'), tree.root, pool))
            yield got or ('invalid', why), time.monotonic() - began
        return
    begun = []
    for _, m in muts:
        source, why = apply.mutant_of(m, tree.root)
        check = None
        if source is not None:
            mutant = pool.name()
            with open(mutant, 'wb') as f:
                f.write(source)
            check = Check(apply.entry_path(m, tree.root)[1], source, db_of(m), m.get('test'),
                          pool, mutant)
        begun.append((check, why))
    for check, why in begun:
        yield (check.verdict(tree.root), check.seconds) if check else (('invalid', why), 0.0)


def follow_preset(root, preset):
    """Configures build/PRESET of the checkout again when its preset gives it other options now
    (tools/check.py): the compile database would give the old ones, and the oracle's build, which
    does so first, would compile everything again. One never configured is left to that build."""
    tools = os.path.join(root, 'tools')
    if not os.path.exists(os.path.join(tools, 'check.py')):  # a unit test's tree
        return
    if tools not in sys.path:
        sys.path.append(tools)
    import check
    if os.path.realpath(check.ROOT) == os.path.realpath(root) and check.configured_here(preset):
        check.ensure_configured(preset)


def compile_pass(muts, preset, tree, dbs=None, log=None, book=verdicts.NoBook(), jobs=JOBS,
                 until=float('inf')):
    """Compiles each mutant of `muts` ((index, entry) pairs), with `jobs` compilers at once;
    prints a line for each that does not build, and returns the pairs that did or could not be
    checked, and the number that did not build. `dbs` ({preset: CompileDb}) keeps the databases
    read for the next call (another spec's); `log` (a times.Recorder) gets each mutant's part
    of the time, `book` (a verdicts.Book) those that do not build. No compiler runs after
    `until`, on time.monotonic's clock: the mutants that it leaves are unchecked, and counted."""
    dbs = {} if dbs is None else dbs

    def db_of(m):
        p = m.get('preset') or preset
        if p not in dbs:
            dbs[p] = CompileDb(os.path.join(tree.root, 'build', p))
        return dbs[p]

    for p in sorted({m.get('preset') or preset for _, m in muts if m.get('test')} - set(dbs)):
        follow_preset(tree.root, p)
    keep, invalid, unchecked, late, took = [], 0, 0, 0, []
    began = time.monotonic()
    os.makedirs(tree.save, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=tree.save, prefix='compile.') as d, \
            Pool(d, jobs, until) as pool:
        for (i, m), ((verdict, detail), seconds) in zip(muts, judged(muts, tree, db_of, pool)):
            took.append(seconds)
            if detail == TIMED_OUT and time.monotonic() >= until:
                late += 1
                took[-1] = 0
            if verdict == 'invalid' and compile_check(
                    apply.entry_path(m, tree.root)[1], db_of(m), m.get('test'), tree.root,
                    pool)[0] != 'built':
                # The unit may not build unmutated either (a generated header not yet made, a
                # stale database): then the pass knows nothing, and the oracle's build decides.
                verdict = 'unchecked'
            if verdict == 'invalid':
                print('[INVALID] %s: %s' % (apply.label_of(m, tree.root, i), detail))
                book.add(m, 'invalid', detail)
                invalid += 1
                continue
            unchecked += verdict == 'unchecked'
            keep.append((i, m))
    if log:
        # Of compilers that ran side by side, each is given its part of the time that passed.
        part = (time.monotonic() - began) / (sum(took) or 1)
        for (_, m), seconds in zip(muts, took):
            if seconds or not late:  # one that was cut off says nothing of the next run
                log.compile(m, seconds * part)
    print('mutate: compile: %d mutant(s), %d built, %d did not, %d unchecked%s' % (
        len(muts), len(muts) - invalid - unchecked, invalid, unchecked,
        ' (%d of them left when the time for this was over: the builds of their oracles compile '
        'them)' % late if late else ''))
    return keep, invalid

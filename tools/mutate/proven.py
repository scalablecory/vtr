"""Verdicts already proven at the same code, for `--skip-proven`. Every run with a baseline
records its `[killed]` and expected `[survives]` entries in build/mutate/proven.json, each
with a digest of the contents of everything the verdict depends on:

  the entry        file, from, to, oracle, filter, preset, limit, "expect"; its file
  a test program   every file it is compiled and linked from, headers included (ninja's
                   lists, read once the baseline has built it), its build commands, the
                   tools they run, and the other files of its component's tests/
  a script test    that of every target it declares, the directory whose CMake files add
                   it, those its command names, and all Python under tools/
  either test      its command and properties, every CMake file and CMakePresets.json
  a command        every file of the repository but mutation specs: nothing says what it
                   reads
  the machine      the kernel, Python, QEMU, and the variables in ENVIRONMENT
  the verdict      tools/check.py and what in tools/mutate/ runs an oracle and reads it

An entry is skipped only when all of that is equal and it passed; what cannot be read means
it runs. The digest is taken after the baseline, before any mutant, and again at the end: an
entry whose files changed in between is recorded without one: it ran, which the gate asks, and is
not skipped (41 entries of crypto were "never ran" at a gate, since a CMakeLists.txt was edited
during their run, whose own file ten later runs had pushed out). A stopped run keeps the verdicts
it has.
An entry that has none (it timed out, or was running at the stop) loses its older record, and
one with two verdicts at one digest counts as unproven there (`differs`). The headers that
ninja listed at the baseline are kept with the records: with the same commands and the same
content of every listed file the list is still right, also when a build that was stopped or
failed has left no object.

Not covered: the C library, tools found on PATH, a new header that would be found before
one the program includes now, and an oracle that fails by chance. The ledgers of
tools/ci/run.py do not fit: they compare modification times, and a mutant changes both the
file's and the built program's."""
import functools
import glob
import hashlib
import json
import os
import platform
import re
import subprocess
import sys
import tempfile

from . import oracle
from . import since

VERSION = 2
ENVIRONMENT = re.compile(r'VTR_|CTEST_|CMAKE_|.*SAN_OPTIONS$|.*SEED|LC_ALL$|LANG$|NO_COLOR$|'
                         r'OMP_NUM_THREADS$|(?:CC|CXX|CFLAGS|CXXFLAGS|CPPFLAGS|LDFLAGS)$')
# Where a run keeps its files is no input.
NO_INPUT_VARIABLE = {'VTR_MUTATE_SAVE'}
JUDGES = ['tools/check.py'] + ['tools/mutate/' + f for f in (
    'apply.py', 'contain.py', 'oracle.py', 'proven.py')]
SPEC = re.compile(r'(?:^|[/_-])mutations\.json$')
DOCUMENT = re.compile(r'(?:^|/)(?:README|CHANGELOG)\.md$')


class Unreadable(Exception):
    """Something the verdict depends on cannot be told; the entry runs."""


def digest(*parts):
    return hashlib.sha256(json.dumps(parts, sort_keys=True).encode()).hexdigest()


def path_of(save):
    return os.path.join(save, 'proven.json')


class Files:
    """The repository's files and the digest of each one's content: git's blob id, which
    `git ls-files -s` has for a file that did not change since it was staged."""

    def __init__(self, root):
        self.root = root
        self.ids = {}
        for line in self.git('ls-files', '-s', '-z'):
            meta, path = line.split('\t', 1)
            self.ids[path] = meta.split()[1]
        for path in self.git('diff-files', '--name-only', '-z') + self.git(
                'ls-files', '--others', '--exclude-standard', '-z'):
            self.ids[path] = self.blob(path)
        self.ids = {p: i for p, i in self.ids.items() if i is not None}

    def git(self, *args):
        p = subprocess.run(['git', *args], cwd=self.root, capture_output=True, text=True)
        if p.returncode:
            raise Unreadable('git %s failed' % args[0])
        return [l for l in p.stdout.split('\0') if l]

    def blob(self, path):
        """git's id of the content of a file (relative or absolute), None if there is none."""
        path = os.path.join(self.root, path)
        try:
            if os.path.islink(path) and path.startswith(self.root + os.sep):
                data = os.fsencode(os.readlink(path))
            else:
                with open(path, 'rb') as f:
                    data = f.read()
        except OSError:
            return None
        return hashlib.sha1(b'blob %d\0' % len(data) + data).hexdigest()

    def one(self, path):
        """(path, id) of a file that must exist."""
        rel = since.relative(path, self.root)
        got = self.ids.get(rel) or self.blob(rel)
        if got is None:
            raise Unreadable('no file ' + rel)
        return rel, got

    def under(self, d):
        """[(path, id)] of the repository's files in the directory `d` ('' or '.': all)."""
        prefix = '' if d in ('', '.') else d.rstrip('/') + '/'
        return sorted((p, i) for p, i in self.ids.items() if p.startswith(prefix))


@functools.cache
def machine_file(path):
    """A file outside the repository (a system header, a compiler), by its stat. Read once a
    run: the Windows SDK's headers are on a drive that takes milliseconds for each."""
    try:
        s = os.stat(path)
    except OSError:
        raise Unreadable('no file ' + path) from None
    return path, s.st_size, s.st_mtime_ns


def run(cmd, cwd):
    try:
        p = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    except OSError as e:
        raise Unreadable('%s: %s' % (cmd[0], e)) from None
    if p.returncode:
        raise Unreadable('%s failed' % ' '.join(cmd[:4]))
    return p.stdout


class Inputs:
    """The digest of what an oracle's verdict depends on, in the tree at `root` as it is
    now. Make a new one after anything was built or edited. `reads` ({'PRESET TARGET': the
    files its objects include}) stands for ninja's lists; without it they are read, into
    `found`."""

    def __init__(self, root, reads=None):
        self.root = os.path.abspath(root)
        self.reads, self.found = reads, {}
        self.files, self.tests, self.built, self.all, self.oracles = None, {}, {}, None, {}

    def of(self, m, preset, timeout):
        """The digest for the entry `m`; Unreadable when it cannot be told."""
        if self.files is None:
            self.files = Files(self.root)
        key = oracle.oracle_key(m, preset, timeout)
        if key not in self.oracles:
            try:
                self.oracles[key] = digest(self.of_all(), self.of_oracle(m, preset))
            except Unreadable as e:
                self.oracles[key] = e
        if isinstance(self.oracles[key], Unreadable):
            raise self.oracles[key]
        return digest(self.oracles[key], self.files.one(m['file']))

    def of_all(self):
        if self.all is None:
            # tools/test-runner/qemu_run.py runs one of these (decision 0049).
            prefix = os.environ.get('VTR_QEMU_PREFIX') or os.path.expanduser(
                '~/.local/opt/qemu-*')
            emulators = sorted(glob.glob(os.path.join(prefix, 'bin', 'qemu-system-*')))
            self.all = [
                [self.files.one(f) for f in JUDGES if f in self.files.ids],
                platform.release(), sys.version, [machine_file(p) for p in emulators],
                sorted((k, v) for k, v in os.environ.items()
                       if ENVIRONMENT.match(k) and k not in NO_INPUT_VARIABLE)]
        return self.all

    def of_oracle(self, m, preset):
        if m.get('cmd'):
            return [x for x in self.files.under('') if not SPEC.search(x[0])]
        preset = m.get('preset') or preset
        return [self.of_test(preset, name) for name in m['test'].split(',') if name]

    # -- a ctest test

    def ctest(self, preset):
        """{name: (test, the directory whose CMake files add it)} of a configured tree."""
        if preset not in self.tests:
            data = json.loads(run(['ctest', '--show-only=json-v1'], self.build_dir(preset)))
            graph = data.get('backtraceGraph', {})
            nodes, files = graph.get('nodes', []), graph.get('files', [])
            helpers = os.path.join(self.root, 'cmake') + os.sep
            self.tests[preset] = {}
            for t in data['tests']:
                where, n = None, t.get('backtrace')
                while n is not None and where is None:
                    if not files[nodes[n]['file']].startswith(helpers):
                        where = os.path.dirname(files[nodes[n]['file']])
                    n = nodes[n].get('parent')
                self.tests[preset][t['name']] = t, where
        return self.tests[preset]

    def build_dir(self, preset):
        return os.path.join(self.root, 'build', preset)

    def of_test(self, preset, name):
        import check  # tools/check.py: what it builds for a test (tools/ is on the path)
        test, where = self.ctest(preset).get(name, (None, None))
        build = self.build_dir(preset)
        # ctest leaves out the command of a program that is not built now.
        command = test and (test.get('command') or check.ctest_file_command(build, name))
        if not command or where is None:
            raise Unreadable('no ctest test %s in %s' % (name, preset))
        props = {p['name']: p['value'] for p in test.get('properties', [])}
        targets = check.test_build_targets(command, props, build)
        if targets is None:
            raise Unreadable(name + ' declares no build target')
        program = command[0].startswith(build + os.sep) and not command[0].endswith('.py')
        where = since.relative(where, self.root)
        read = {p for p in self.files.ids if p == 'CMakePresets.json' or
                p.endswith(('CMakeLists.txt', '.cmake'))}
        dirs = [os.path.join(where, 'tests') if program else where]
        for word in command + list(props.get('REQUIRED_FILES') or []):
            self.named(word, read, dirs, program)
        out = [preset, command, sorted(props.items()),
               [machine_file(w) for w in command if os.path.isabs(w) and os.path.isfile(w)
                and not w.startswith(self.root + os.sep)]]
        for target in sorted(targets):
            built, commands = self.of_target(preset, target)
            out.append(built)
            for word in re.findall(r'-D\w+=\\?["\']*([^\s"\'\\]+)', commands):
                self.named(word, read, dirs, True)
        if not program:
            read |= {p for p in self.files.ids if p.startswith('tools/') and p.endswith('.py')}
        for d in dirs:
            read |= {p for p, _ in self.files.under(d) if not SPEC.search(p)
                     and not DOCUMENT.search(p)}
        return out + [[self.files.one(p) for p in sorted(read)]]

    def named(self, word, read, dirs, program):
        """Adds the file or directory of the repository that a word names; a script brings
        the directory it is in."""
        if not word.startswith(self.root + os.sep) or word.startswith(
                os.path.join(self.root, 'build') + os.sep):
            return
        rel = since.relative(word, self.root)
        if os.path.isdir(word):
            dirs.append(rel)
        elif rel in self.files.ids:
            read.add(rel)
            if not program:
                dirs.append(os.path.dirname(rel))

    def of_target(self, preset, target):
        """(digest, build commands) of a built target."""
        if (preset, target) not in self.built:
            build = self.build_dir(preset)
            inputs = run(['ninja', '-t', 'inputs', target], build).splitlines()
            commands = run(['ninja', '-t', 'commands', target], build)
            made = {l.rsplit(': ', 1)[0]
                    for l in run(['ninja', '-t', 'targets', 'all'], build).splitlines()}
            name = '%s %s' % (preset, target)
            if self.reads is None:
                included = self.found[name] = self.included(
                    build, [i for i in inputs if i.endswith(('.o', '.obj'))])
            elif name in self.reads:
                included = self.reads[name]
            else:
                raise Unreadable('no list of what %s includes' % name)
            read = []
            for path in sorted(set(inputs).union(included)):
                full = os.path.normpath(os.path.join(build, path))
                if path in made or os.path.relpath(full, build) in made:
                    continue  # a step's output: the step and its inputs are in the lists
                if not full.startswith(self.root + os.sep):
                    read.append(machine_file(full))
                elif not os.path.isdir(full):
                    read.append(self.files.one(full))
            tools = {w for w in re.findall(r'(?:^|\s)(/[^\s;&|]+)', commands)
                     if not w.startswith(self.root + os.sep) and os.path.isfile(w)
                     and os.access(w, os.X_OK)}
            self.built[preset, target] = (
                digest(target, commands, read, sorted(machine_file(t) for t in tools)), commands)
        return self.built[preset, target]

    @staticmethod
    def included(build, objects):
        """The files that built objects were compiled from, as ninja recorded them."""
        deps, seen = set(), set()
        for line in run(['ninja', '-t', 'deps', *objects], build).splitlines() if objects else ():
            if line.startswith('    '):
                deps.add(line.strip())
            elif ': #deps ' in line and line.endswith('(VALID)'):
                seen.add(line.split(': #deps ')[0])
        if set(objects) - seen:
            raise Unreadable('%s is not built' % min(set(objects) - seen))
        return sorted(deps)


class Proofs:
    """The records of `tree` (apply.Tree), and what this run adds to them."""

    def __init__(self, tree, preset, timeout=None, make=Inputs):
        self.tree, self.preset, self.timeout, self.make = tree, preset, timeout, make
        self.records, self.reads = self.read()
        self.now = {}  # oracle key: the Inputs taken after its baseline
        self.ran = {}  # entry key: (entry, digest or None, verdicts)
        self.loose = []  # the entries whose pass save() kept without a digest

    def read(self):
        """({entry key: its record}, {'PRESET TARGET': the files it includes})."""
        try:
            with open(path_of(self.tree.save), encoding='utf-8') as f:
                data = json.load(f)
            if data.get('version') == VERSION:
                paths = data['paths']
                return dict(data['entries']), {
                    name: [paths[i] for i in at] for name, at in data['reads'].items()}
        except (OSError, ValueError, KeyError, IndexError, TypeError, AttributeError):
            pass
        return {}, {}

    def key(self, m):
        """The entry's own text, with the options that change its run."""
        cmd = m.get('cmd')
        return digest(since.relative(m['file'], self.tree.root), m['from'], m['to'], cmd,
                      None if cmd else [m.get('test'), m.get('filter'),
                                        m.get('preset') or self.preset],
                      m.get('timeout') or self.timeout, m.get('expect'))

    def proven(self, entries):
        """The ids (id()) of those of `entries` with a record at the tree as it is."""
        inputs, out = self.make(self.tree.root, self.reads), set()
        for m in entries:
            record = self.records.get(self.key(m))
            if not record or record['verdict'] not in ('killed', 'expected'):
                continue
            try:
                if inputs.of(m, self.preset, self.timeout) == record['digest']:
                    out.add(id(m))
            except (Unreadable, ValueError, KeyError):
                pass
        return out

    def baseline(self, entries):
        """Called when the oracles of `entries` have passed on the unmodified tree."""
        inputs = self.make(self.tree.root)
        for m in entries:
            k = oracle.oracle_key(m, self.preset, self.timeout)
            self.now.setdefault(k, inputs)
            try:  # read now: the mutants change what is built
                got = self.now[k].of(m, self.preset, self.timeout)
            except (Unreadable, ValueError, KeyError):
                got = None
            self.ran.setdefault(self.key(m), (m, got, []))
        self.reads.update(inputs.found)

    def start(self, m):
        """The entry's mutant is about to run: until it has a verdict, it has none."""
        if self.key(m) in self.ran:
            self.ran[self.key(m)][2].append('invalid')

    def verdict(self, m, verdict):
        if self.key(m) in self.ran:
            self.ran[self.key(m)][2][-1] = verdict

    def kept(self):
        """How many of the entries that ran have a proof (after save)."""
        found = [self.records.get(k, {}) for k, v in self.ran.items() if v[2]]
        return sum(r.get('verdict') in ('killed', 'expected') and r['digest'] is not None
                   for r in found)

    def told(self):
        """What save() has to say, or None: which verdicts --skip-proven will not find."""
        if not self.loose:
            return None
        return ('mutate: [note] %d of %d verdicts are of no one code: what their oracles read '
                'changed during the run (a test reads every CMake file, a command every file but '
                'the specs), or cannot be told; a gate takes these entries as run, and '
                '--skip-proven runs them again' % (
                    len(self.loose), sum(bool(v[2]) for v in self.ran.values())))

    def save(self):
        """Writes the verdicts the run has and drops those it unsettled, in one step."""
        ran = {k: v for k, v in self.ran.items() if v[2]}
        if not ran:
            return
        inputs = self.make(self.tree.root, self.reads)
        records, self.loose = self.read()[0], []
        for key, (m, before, verdicts) in ran.items():
            old = records.pop(key, None)
            try:
                same = before is not None and before == inputs.of(m, self.preset, self.timeout)
            except (Unreadable, ValueError, KeyError):
                same = False
            if not same:
                # No proof, but a verdict: without it the entry "never ran", some runs later.
                if verdicts[-1] != 'invalid':
                    records[key] = {'digest': None, 'verdict': verdicts[-1]}
                    self.loose += [m] * (verdicts[-1] in ('killed', 'expected'))
                continue
            known = [old['verdict']] if old and old['digest'] == before else []
            judged = {v for v in verdicts + known if v != 'invalid'}
            if len(judged) > 1 or 'differs' in judged:
                records[key] = {'digest': before, 'verdict': 'differs'}
            elif 'invalid' not in verdicts:
                # A survivor's is kept to tell a later kill at this digest from a proof.
                records[key] = {'digest': before, 'verdict': verdicts[0]}
        paths = sorted({p for read in self.reads.values() for p in read})
        at = {p: i for i, p in enumerate(paths)}
        os.makedirs(self.tree.save, exist_ok=True)
        fd, temp = tempfile.mkstemp(dir=self.tree.save, prefix='proven.')
        with os.fdopen(fd, 'w', encoding='utf-8') as f:
            json.dump({'version': VERSION, 'entries': records, 'paths': paths,
                       'reads': {n: [at[p] for p in read] for n, read in self.reads.items()}},
                      f)
        os.replace(temp, path_of(self.tree.save))
        self.records = records

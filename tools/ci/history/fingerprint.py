"""The code a test or a mutation entry runs, as one digest: equal digests, equal code. It is
computed from source files, not from what was built, so a fix or a merge changes it before
anything is rebuilt, and from git's blob ids (snapshot.py), so it costs a lookup per file.

  a compiled test   the checkout's files its build targets are made from (graph.py: their
                    sources and the headers ninja recorded for each object), the commands'
                    text (rules, flags, defines, include paths), the files under tests/ of
                    the directory whose CMakeLists.txt adds the test (data it reads by a
                    compiled-in path; proven.py takes the same), and the test's command
                    and properties
  a script test     the same for the targets its build-target labels name, its script and
                    the Python it imports (pydeps.py), the files and directories of the
                    checkout its command names, and the files of the directory whose
                    CMakeLists.txt adds it
  either            but mutation specs and README, CHANGELOG and USAGE documents
  a "cmd" entry     the files of the checkout its command names, and the Python they
                    import, with the mutated file
  a "test" entry    the fingerprints of its tests on its preset, with the mutated file
  every entry       its own text (from, to, test, filter, preset, expect)

The input sets are read from the current tree (its build trees and its files). So a run's
fingerprint is computed when it is recorded, in its own checkout (record.py): later, or in
another, the sets and the flags are not those that it ran with.

A target that was never built has no record of its headers: the files of its component's
include/ stand for them and the fingerprint is coarse. A preset with no build tree has
no fingerprint for its tests (None: not known).

Not seen: the compiler, the C library and other files outside the checkout (a system
header, a shared library loaded at run time, QEMU and its firmware), a variable of the
environment, a file a test reads by a name it computes, and a CMake file whose change
alters no edge's text (ccache is shared, so its build is cheap)."""
import bisect
import hashlib
import json
import os
import pickle
import re
import subprocess
import sys

from . import graph as graphs
from . import pydeps
from . import snapshot as snapshots

# fp-2: a result's own at its run (record.py). Those before could be by another checkout's inputs.
VERSION = 'fp-2'
SPEC = re.compile(r'(?:^|[/_-])mutations\.json$')
DOCUMENT = re.compile(r'(?:^|/)(?:README|CHANGELOG|USAGE)\.md$')
TOOLS = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def digest(text, paths, blobs):
    h = hashlib.sha256(VERSION.encode() + b'\0' + text.encode('utf-8', 'surrogateescape'))
    for p in sorted(paths):
        h.update(b'\0%s\0%s' % (p.encode('utf-8', 'surrogateescape'),
                                (blobs.get(p) or '-').encode()))
    return h.hexdigest()[:24]


def stat_key(path):
    try:
        s = os.stat(path)
        return [s.st_size, s.st_mtime_ns]
    except OSError:
        return None


def definer_of(test, nodes, files, root):
    """The directory whose CMakeLists.txt adds the test (ctest's JSON entry): the first
    file up its backtrace that is not one of cmake/'s helpers."""
    helpers = os.path.join(root, 'cmake') + os.sep
    n = test.get('backtrace')
    while n is not None and n < len(nodes):
        f = files[nodes[n]['file']]
        if not f.startswith(helpers):
            return os.path.dirname(f)
        n = nodes[n].get('parent')
    return None


def listing(build_dir):
    """ctest's JSON listing of a configured tree; None when ctest cannot list it."""
    try:
        p = subprocess.run(['ctest', '--show-only=json-v1'], cwd=build_dir,
                           capture_output=True, text=True)
    except OSError:
        return None
    if p.returncode:
        return None
    try:
        return json.loads(p.stdout)
    except ValueError:
        return None


def build_targets(command, props, build_dir):
    """check.py's targets of a test: a set, or None for the whole tree."""
    if TOOLS not in sys.path:
        sys.path.insert(0, TOOLS)
    import check  # noqa: E402  tools/check.py
    try:
        return check.test_build_targets(command, props, build_dir)
    except ValueError:
        return None


class Tests:
    """The tests of one preset's build tree, and the inputs of each. `data` stands for the
    tree's listing (a test's); `make_graph` for graph.Graph."""

    def __init__(self, root, preset, files, imports, data=None, make_graph=None, cache=None):
        self.root, self.preset, self.files, self.imports = root, preset, files, imports
        self.build_dir = os.path.join(root, 'build', preset)
        self.configured = os.path.isfile(os.path.join(self.build_dir, 'build.ninja'))
        if data is None and self.configured:
            data = listing(self.build_dir)
        self.info = {}  # name: (command, properties, definer directory)
        if data:
            gr = data.get('backtraceGraph', {})
            nodes, gfiles = gr.get('nodes', []), gr.get('files', [])
            commands = None
            for t in data.get('tests', []):
                command = t.get('command')
                if not command:
                    if commands is None:
                        if TOOLS not in sys.path:
                            sys.path.insert(0, TOOLS)
                        import check  # noqa: E402
                        commands = check.ctest_file_commands(self.build_dir)
                    command = commands.get(t['name'], [])
                props = {p['name']: p['value'] for p in t.get('properties', [])}
                if props.get('DISABLED'):  # ctest never runs it
                    continue
                self.info[t['name']] = (command, props, definer_of(t, nodes, gfiles, root))
        elif data is None:
            # No tree: the tests its CMake files would register, with their labels, so that
            # a sample can reach them too (its configure is priced: pack.py).
            if TOOLS not in sys.path:
                sys.path.insert(0, TOOLS)
            import cmake_tests  # noqa: E402  tools/cmake_tests.py
            try:
                labels = cmake_tests.test_labels(preset, root)
            except Exception:  # noqa: BLE001  unreadable CMake files: no tests known
                labels = {}
            for name, lb in labels.items():
                self.info[name] = ([], {'LABELS': list(lb)}, None)
        self.make_graph = make_graph or (lambda: graphs.Graph(root, self.build_dir))
        self.cache = cache  # a path for the graph's closures, or None
        self._graph = None
        self._inputs = {}
        self._targets = None
        self._under, self._sorted = {}, None

    def names(self):
        return list(self.info)

    def graph(self):
        if self._graph is None:
            self._graph = self.make_graph()
        return self._graph

    def key(self):
        """What the input sets depend on besides the checkout's files."""
        return [self.preset, stat_key(os.path.join(self.build_dir, 'build.ninja')),
                stat_key(os.path.join(self.build_dir, '.ninja_deps'))]

    def target_inputs(self, target):
        """(paths, texts, coarse) of a target, from the cache when the tree is unchanged."""
        if self._targets is None:
            self._targets = {}
            if self.cache:
                try:
                    with open(self.cache, 'rb') as f:
                        key, data = pickle.load(f)
                    if key == self.key():
                        self._targets = data
                except (OSError, ValueError, EOFError, pickle.UnpicklingError, TypeError):
                    pass
            self._dirty = False
        if target not in self._targets:
            got = self.graph().inputs(target)
            self._targets[target] = None if got is None else (
                frozenset(got[0]), tuple(got[1]), got[2])
            self._dirty = True
        return self._targets[target]

    def save(self):
        if self.cache and self._targets is not None and getattr(self, '_dirty', False):
            try:
                os.makedirs(os.path.dirname(self.cache), exist_ok=True)
                tmp = self.cache + '.%d.tmp' % os.getpid()
                with open(tmp, 'wb') as f:
                    pickle.dump((self.key(), self._targets), f)
                os.replace(tmp, self.cache)
            except OSError:
                pass

    def under(self, d):
        """The files under the directory `d`, but mutation specs and documents."""
        prefix = d.rstrip('/') + '/'
        if prefix not in self._under:
            if self._sorted is None:
                self._sorted = sorted(self.files)
            i = bisect.bisect_left(self._sorted, prefix)
            j = bisect.bisect_left(self._sorted, prefix[:-1] + chr(ord('/') + 1))
            self._under[prefix] = frozenset(p for p in self._sorted[i:j]
                                            if not SPEC.search(p) and not DOCUMENT.search(p))
        return self._under[prefix]

    def named(self, words):
        """The checkout's files that the words name, as absolute paths (a directory: all its
        files), and the Python those import."""
        out, build = set(), os.path.join(self.root, 'build') + os.sep
        for w in words:
            if not isinstance(w, str) or not w.startswith(self.root + os.sep) or \
                    w.startswith(build):
                continue
            rel = os.path.relpath(w, self.root)
            if rel in self.files:
                out.add(rel)
            elif os.path.isdir(w):
                out |= self.under(rel)
        return self.imports.closure(out) | out

    def inputs(self, name):
        """(paths, text, coarse) of the test `name`, None when it cannot be told."""
        if name in self._inputs:
            return self._inputs[name]
        out = None
        if name in self.info and self.configured:
            command, props, definer = self.info[name]
            targets = build_targets(command, props, self.build_dir)
            paths, texts, coarse = set(), [], False
            for t in sorted(targets) if targets is not None else ['all']:
                got = self.target_inputs(t)
                if got is None:
                    coarse = True
                    continue
                paths |= got[0]
                texts += got[1]
                coarse = coarse or got[2]
            words = list(command) + list(props.get('REQUIRED_FILES') or [])
            paths |= self.named(words)
            if definer and definer.startswith(self.root + os.sep):
                # A compiled test reads data under its component's tests/ (proven.py does
                # the same); a script, what is beside its CMakeLists.txt.
                program = bool(command) and command[0].startswith(self.build_dir + os.sep) \
                    and not command[0].endswith('.py')
                d = os.path.relpath(definer, self.root)
                paths |= self.under(os.path.join(d, 'tests') if program else d)
            norm = json.dumps([command, sorted((k, v) for k, v in props.items()
                                               if k != 'WORKING_DIRECTORY')], sort_keys=True)
            norm = norm.replace(self.build_dir, '@BUILD').replace(self.root, '@ROOT')
            out = (frozenset(paths), norm + '\n' + '\n'.join(texts), coarse)
        self._inputs[name] = out
        return out


def entry_text(m):
    return json.dumps({k: m.get(k) for k in ('file', 'from', 'to', 'test', 'filter', 'preset',
                                             'cmd', 'expect', 'timeout')}, sort_keys=True)


GLOB = re.compile(r'[*?\[]')


class State:
    """The tree at `root` as it is now: its snapshot, files and build trees. `tests` gives
    {preset: Tests} to use instead of reading them (a test's)."""

    def __init__(self, root, cache_dir=None, tests=None, snap=None):
        self.root = os.path.realpath(root)
        self.snap = snap or snapshots.take(self.root)
        self.blobs = snapshots.Blobs(self.root)
        self.current = (self.blobs.at(self.snap) if self.snap else None) or {}
        self.files = frozenset(self.current)
        self.imports = pydeps.Imports(self.root, self.files)
        self.cache_dir = cache_dir
        self.tests = dict(tests or {})
        self._cmd, self._dirs, self._sorted = {}, None, None
        self._memo_of, self._memo = None, {}

    def of(self, preset):
        if preset not in self.tests:
            cache = None
            if self.cache_dir:
                cache = os.path.join(self.cache_dir, 'inputs', hashlib.sha256(
                    os.path.join(self.root, 'build', preset).encode()).hexdigest()[:16])
            self.tests[preset] = Tests(self.root, preset, self.files, self.imports,
                                       cache=cache)
        return self.tests[preset]

    def again(self, preset):
        """of(), read anew: after a build."""
        self.tests.pop(preset, None)
        self._memo = {}
        return self.of(preset)

    def key(self, presets):
        """The cache key of the current fingerprints over `presets`' trees."""
        return hashlib.sha256(json.dumps([VERSION, self.snap.key() if self.snap else None,
                                          [self.of(p).key() for p in sorted(presets)]])
                              .encode()).hexdigest()[:32]

    def save(self):
        for t in self.tests.values():
            t.save()

    def prefixed(self, prefix):
        if self._sorted is None:
            self._sorted = sorted(self.files)
        i = bisect.bisect_left(self._sorted, prefix)
        j = bisect.bisect_left(self._sorted, prefix[:-1] + chr(ord(prefix[-1]) + 1))
        return self._sorted[i:j]

    def cmd_inputs(self, cmd):
        """The checkout's files a "cmd" names (a word that is a file, or a pattern under a
        directory it names) and the Python they import."""
        if cmd in self._cmd:
            return self._cmd[cmd]
        words = [w.strip('\'"') for w in re.split(r'[\s;&|()<>]+', cmd) if w]
        if self._dirs is None:
            self._dirs = {os.path.dirname(p) for p in self.files}
            self._dirs |= {os.path.dirname(d) for d in list(self._dirs)}
            for d in list(self._dirs):
                while d:
                    d = os.path.dirname(d)
                    self._dirs.add(d)
        dirs = [w.rstrip('/') for w in words if w.rstrip('/') in self._dirs and w.rstrip('/')]
        found = set()
        for w in words:
            if w in self.files:
                found.add(w)
            elif GLOB.search(w) or w.endswith('.py'):
                pat = re.compile(re.escape(w).replace(r'\*', '[^/]*').replace(r'\?', '[^/]'))
                for d in dirs:
                    found |= {p for p in self.prefixed(d + '/') if pat.fullmatch(p[len(d) + 1:])}
        out = frozenset(self.imports.closure(found) | found)
        self._cmd[cmd] = out
        return out

    def ctest(self, preset, name, blobs):
        """(fingerprint, coarse) of a test at `blobs` ({path: blob}); (None, None) when
        not known."""
        if self._memo_of is not blobs:  # the digests of one snapshot's blobs at a time
            self._memo_of, self._memo = blobs, {}
        if (preset, name) not in self._memo:
            got = self.of(preset).inputs(name)
            self._memo[preset, name] = (None, None) if got is None else (
                digest(got[1], got[0], blobs), got[2])
        return self._memo[preset, name]

    def entry(self, m, blobs, default_preset='linux-gcc'):
        """(fingerprint, coarse) of a mutation entry at `blobs`."""
        text, coarse = [entry_text(m)], False
        paths = {m.get('file')}
        if m.get('cmd'):
            paths |= self.cmd_inputs(m['cmd'])
        else:
            preset = m.get('preset') or default_preset
            for name in (m.get('test') or '').split(','):
                if not name:
                    continue
                fp, c = self.ctest(preset, name, blobs)
                if fp is None:
                    return None, None
                text.append(fp)
                coarse = coarse or c
        return digest('\n'.join(text), [p for p in paths if p], blobs), coarse

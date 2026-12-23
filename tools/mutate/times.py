"""How long the oracles took here, for `--estimate` and the limit without `--yes`: every run
records its baselines, compile checks, mutants and the rest of its time, the tool's own part,
in build/mutate/times.json (the last KEEP of each). A new worktree has no times of its own,
so the files of the repository's other worktrees are read too; an oracle's own times come
from this tree when it has any."""
import json
import os
import re
import subprocess
import tempfile

KEEP = 8
VERSION = 1
# check.py's line for a build or a configure: the part of a baseline that is not the test.
BUILD_LINE = re.compile(r'^\[ok\] (?:build|configure) .*\((\d+(?:\.\d+)?) s\)$', re.M)


def oracle_name(m, preset):
    """The key of the entry's oracle: its command, or its test, filter and preset."""
    if m.get('cmd'):
        return 'cmd ' + m['cmd']
    return 'test %s %s %s' % (m.get('preset') or preset, m['test'], m.get('filter') or '')


def compile_name(m, preset):
    return '%s %s' % (m.get('preset') or preset, os.path.normpath(m['file']))


def tool_name(muts, preset, since):
    """The key of the tool's own part of a run: what it reads depends on the presets (one
    ctest and ninja query each, the headers for a digest) and on whether --since chose."""
    where = {'cmd' if m.get('cmd') else m.get('preset') or preset for m in muts}
    return ' '.join(['since'] * bool(since) + sorted(where))


def path_of(save):
    """The times' file in `save`, a tree's directory for the originals (build/mutate)."""
    return os.path.join(save, 'times.json')


def read(path):
    """The recorded times at `path`: {'run', 'build', 'mutant', 'compile', 'tool': {key:
    [seconds]}, 'kind': {key: kind}}, all empty when it is absent or not this version's."""
    out = {'run': {}, 'build': {}, 'mutant': {}, 'compile': {}, 'tool': {}, 'kind': {}}
    try:
        with open(path, encoding='utf-8') as f:
            data = json.load(f)
        if data.get('version') == VERSION:
            for part in out:
                out[part].update(data.get(part) or {})
    except (OSError, ValueError, AttributeError, TypeError):
        pass
    return out


def worktrees(root):
    """The repository's other worktrees."""
    p = subprocess.run(['git', 'worktree', 'list', '--porcelain'], cwd=root,
                       capture_output=True, text=True)
    here = os.path.realpath(root)
    return [d for d in (l[9:] for l in p.stdout.splitlines() if l.startswith('worktree '))
            if os.path.realpath(d) != here]


def known(tree):
    """The times of `tree` (apply.Tree), and those of the other worktrees for what it never
    ran; only its own when its originals are kept elsewhere (a unit test's run)."""
    out = read(path_of(tree.save))
    default = os.path.join('build', 'mutate')
    if os.path.realpath(tree.save) != os.path.realpath(os.path.join(tree.root, default)):
        return out
    for other in worktrees(tree.root):
        for part, table in read(path_of(os.path.join(other, default))).items():
            for key, value in table.items():
                out[part].setdefault(key, value)
    return out


class Recorder:
    """Collects a run's times; save() adds them to the file of `tree` (apply.Tree)."""

    def __init__(self, tree, preset, kind_of):
        self.path, self.preset, self.kind_of = path_of(tree.save), preset, kind_of
        self.new = []
        self.parts = 0.0  # what baseline, mutant and compile were given in all
        self.complete = True

    def untimed(self):
        """An oracle ran whose time says nothing: the tool's own part cannot be told."""
        self.complete = False

    def whole(self, muts, since, seconds):
        """The run of `muts` took `seconds` from start to end."""
        if self.complete and muts:
            self.new.append(('tool', tool_name(muts, self.preset, since),
                             max(0, seconds - self.parts)))

    def baseline(self, m, seconds, out):
        """A baseline that passed: `out` is its output, whose build lines are kept apart."""
        built = min(seconds, sum(float(s) for s in BUILD_LINE.findall(out)))
        self.parts += seconds
        key = oracle_name(m, self.preset)
        self.new += [('run', key, seconds - built), ('kind', key, self.kind_of(m))]
        if not m.get('cmd'):
            self.new.append(('build', key, built))

    def mutant(self, m, seconds):
        self.parts += seconds
        key = oracle_name(m, self.preset)
        self.new += [('mutant', key, seconds), ('kind', key, self.kind_of(m))]

    def compile(self, m, seconds):
        self.parts += seconds
        self.new.append(('compile', compile_name(m, self.preset), seconds))

    def save(self):
        """Written whole or not at all: another worktree may be reading it."""
        if not self.new:
            return
        data = read(self.path)
        for part, key, value in self.new:
            if part == 'kind':
                data[part][key] = value
            else:
                data[part][key] = (data[part].get(key) or [])[-(KEEP - 1):] + [round(value, 2)]
        self.new = []
        data['version'] = VERSION
        os.makedirs(os.path.dirname(self.path), exist_ok=True)
        fd, tmp = tempfile.mkstemp(dir=os.path.dirname(self.path), suffix='.tmp')
        with os.fdopen(fd, 'w', encoding='utf-8') as f:
            json.dump(data, f, indent=0, sort_keys=True)
        os.replace(tmp, self.path)

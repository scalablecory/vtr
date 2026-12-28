"""What `check.py gate` remembers in build/gate/: the tests and standalone builds that passed,
with the content of everything they were built from, so that a component whose files are the
same is not tested again; and how long each step took, for the estimate that it prints first
(tools/gate_price.py).

A step's `directories` are those of the components it was built from: whose files ninja lists
for the programs it built, with the headers that each object included, and whose files or
programs its tests' commands name; its own; and any that a script of these has the path of.
A pass counts while the content of all this is the same:

  every file in those directories, ignored by git or not, and every file's mode
  every file in no component's directory (tools/, cmake/, tests/), but for the project's
  documents (APART, and the pages in the root directory)
  every CMake file: a new test or a new dependency is a change of one, or of the above
  the machine: kernel, Python, QEMU, environment, compilers, installed packages

  the options that the build tree was configured with (OPTIONS)

and for a week. Not seen: a new Windows SDK. The release check is never left out, since it
compares with main.

Every path in it is from the checkout's root, so a pass in one worktree of this machine counts
in another whose files are the same (`gated`, for `tools/merge.py tests`)."""
import glob
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import processors  # noqa: E402  how many this gate may use
from ci import deps_passed  # noqa: E402  the note of a pass of `ci.sh deps`
from mutate import proven  # noqa: E402  the content of the tree's files

A_WEEK = 7 * 24 * 3600
KEPT = 5  # times for each step
APART = ('.claude', 'bug-reports', 'design', 'plan', 'research', 'showcases')
PAGES = re.compile(r'[^/]+\.md$')  # in the root directory
CMAKE = re.compile(r'(^|/)CMakeLists\.txt$|\.cmake$')
PROGRAMS = ('g++-14', 'clang++-20', 'ld.lld-20', 'cmake', 'ninja', 'ctest', 'qemu-aarch64',
            'aarch64-linux-gnu-g++-14')
PACKAGES = '/var/lib/dpkg/status'
OPTIONS = re.compile(r'(VTR_\w+|CMAKE_BUILD_TYPE|CMAKE_TOOLCHAIN_FILE|CMAKE_\w+_COMPILER|'
                     r'CMAKE_(C|CXX|ASM|EXE_LINKER|SHARED_LINKER|MODULE_LINKER)_FLAGS\w*):'
                     r'(?!INTERNAL|STATIC)\w+=')


# Where the records are, in place of the checkout's build/gate: for the tests.
WHERE = None


def path(root, name):
    return os.path.join(WHERE or os.path.join(root, 'build', 'gate'), name)


def load(root, name):
    try:
        with open(path(root, name), encoding='utf-8') as f:
            data = json.load(f)
        return data if isinstance(data, dict) else {}
    except (OSError, ValueError):
        return {}


def save(root, name, data):
    os.makedirs(path(root, ''), exist_ok=True)
    with open(path(root, name) + '.tmp', 'w', encoding='utf-8') as f:
        json.dump(data, f, indent=0, sort_keys=True)
    os.replace(path(root, name) + '.tmp', path(root, name))


def deps_again(root):
    """Why a pass of `ci.sh deps` that is on record here (tools/ci/deps_passed.py) no longer
    counts, or None when there is none, or it does."""
    try:
        with open(deps_passed.note(root), encoding='utf-8') as f:
            was = json.load(f)
        then, now = ({name: rest for name, *rest in trees}
                     for trees in (was['configured'], deps_passed.configured(root)))
        when = time.strftime('%H:%M', time.localtime(was['at']))
        if not 0 <= time.time() - was['at'] < deps_passed.A_DAY:
            return 'its last pass here is over a day old'
        if then != now:
            other = sorted(n for n in then.keys() | now.keys() if then.get(n) != now.get(n))
            return '%s configured since it passed at %s (check.py warm first, then ci.sh deps, ' \
                   'then the gate)' % (', '.join(other) + (' was' if len(other) == 1 else ' were'),
                                       when)
        if was['tree'] != deps_passed.tree(root):
            return 'a file, main or origin/main changed since it passed at %s' % when
    except (OSError, ValueError, KeyError, TypeError, subprocess.CalledProcessError):
        pass
    return None


# -- what a component is built from

class Tree:
    """The files of the repository at `root`, by the directory that owns them, as they are
    now. `components`: {name: directory}. proven.Unreadable when git cannot tell."""

    def __init__(self, root, components):
        self.root, self.components = root, components
        self.files = proven.Files(root)
        self.under, self.always = {}, []
        tops = {*components.values(), *APART}
        for f in sorted(self.files.ids):
            top = self.top(f, tops)
            if top is not None:
                self.under.setdefault(top, []).append(f)
            if CMAKE.search(f) or (top is None and not PAGES.fullmatch(f)):
                self.always.append(f)

    @staticmethod
    def top(file, tops):
        """The directory among `tops` that holds `file` (from the root), or None."""
        at = os.path.dirname(file)
        while at and at not in tops:
            at = os.path.dirname(at)
        return at or None

    def of_build(self, build, targets, tests=(), whole=None):
        """The directories that the `targets` built in `build` came from, and those that the
        commands and properties of these ctest `tests` name. `whole`: the target of the
        component's directory, whose examples and benchmarks may not be built: their sources
        count, and the headers of those that are."""
        def inputs(*of):
            if not of:  # tests that need no target; ninja would take none for all
                return [], []
            found = proven.run(['ninja', '-t', 'inputs', *of], build).splitlines()
            return found, [f for f in found if f.endswith(('.o', '.obj'))]
        lines, objects = inputs(*sorted(targets))
        if whole:
            more, theirs = inputs(whole)
            old = proven.run(['ninja', '-t', 'deps', *theirs], build) if theirs else ''
            lines += more + [f.strip() for f in old.splitlines() if f.startswith('    ')]
        said = [json.dumps([t.get('command'), t.get('properties')]) for t in
                json.loads(proven.run(['ctest', '--show-only=json-v1'], build))['tests']
                if t['name'] in tests] if tests else []
        read = {*lines, *proven.Inputs.included(build, objects),
                *(p for s in said for p in re.findall(r'/[^\s;,:=\'"\\]+', s))}
        programs = os.path.join(build, 'vtr') + '/'
        found = set()
        for f in read:
            f = os.path.normpath(os.path.join(build, f))
            if f.startswith(programs):
                found.add(self.components.get(f[len(programs):].split('/')[0]))
            elif f.startswith(self.root + '/'):
                found.add(self.top(os.path.relpath(f, self.root) + '/', self.under))
        return found - {None}

    def directories(self, own, built):
        """`own` and `built`, with those whose path a script or a CMake file in them has."""
        found, todo = set(), {own, *built}
        while todo:
            one = todo.pop()
            found.add(one)
            text = '\n'.join(self.read(f) for f in self.under.get(one, ())
                             if f.endswith(('.py', '.sh')) or CMAKE.search(f))
            todo |= {t for t in self.under if t + '/' in text} - found
        return sorted(found)

    def read(self, file):
        with open(os.path.join(self.root, file), encoding='utf-8', errors='replace') as f:
            return re.sub(r'(?m)(^|\s)#.*', '', f.read())

    def digest(self, dirs):
        """One word for the content of all that a step built from `dirs` depends on."""
        files = {*self.always, *(f for d in dirs for f in self.under.get(d, ()))}
        ignored = self.files.git('ls-files', '--others', '--ignored', '--exclude-standard',
                                 '-z', '--', *dirs, 'tools', 'cmake')
        return proven.digest(
            machine(), [(f, self.files.ids[f], os.access(os.path.join(self.root, f), os.X_OK))
                        for f in sorted(files)],
            [(f, self.files.blob(f)) for f in sorted(ignored) if not f.endswith('.pyc')])


def stat(file):
    try:
        s = os.stat(file)
    except OSError:
        return file, None
    return file, s.st_size, s.st_mtime_ns


def machine():
    prefix = os.environ.get('VTR_QEMU_PREFIX') or os.path.expanduser('~/.local/opt/qemu-*')
    programs = [shutil.which(p) or p for p in PROGRAMS]
    programs += sorted(glob.glob(os.path.join(prefix, 'bin', 'qemu-system-*')))
    return [platform.release(), sys.version, [stat(p) for p in [*programs, PACKAGES]],
            sorted((k, v) for k, v in os.environ.items()
                   if proven.ENVIRONMENT.match(k) and k != 'CMAKE_BUILD_PARALLEL_LEVEL')]


def options(root, step):
    """What the build tree of a `tests PRESET` step was configured with, the checkout's path
    left out of it; None when it is not configured, or for another step."""
    words = step.split()
    if words[0] != 'tests':
        return None
    try:
        with open(os.path.join(root, 'build', words[1], 'CMakeCache.txt'),
                  encoding='utf-8', errors='replace') as f:
            return proven.digest(sorted(line.strip().replace(os.path.abspath(root), '.')
                                        for line in f if OPTIONS.match(line)))
    except OSError:
        return None


# -- the steps that passed

def record(tree, name, own, steps, before, now=None, tests=None):
    """Notes the steps of component `name` that passed: `steps`, {step: the directories it was
    built from}. `before`, the Tree at the gate's start: a step whose files changed since is
    not noted. `tests`: {step: the ctest tests that ran}. The steps that were noted."""
    data = load(tree.root, 'passed.json')
    mine = data.setdefault(name, {})
    noted = []
    for step, built in steps.items():
        dirs = tree.directories(own, built)
        inputs = tree.digest(dirs)
        if before.digest(dirs) == inputs:
            mine[step] = {'inputs': inputs, 'directories': dirs,
                          'options': options(tree.root, step),
                          'tests': sorted((tests or {}).get(step, ())),
                          'at': time.time() if now is None else now}
            noted.append(step)
    save(tree.root, 'passed.json', data)
    return noted


def passed(tree, name, steps, now=None, env=os.environ):
    """When every one of `steps` passed on these same files, the oldest one's time, or None.
    Never under CI, nor after a week."""
    if not steps or in_ci(env):
        return None
    now = time.time() if now is None else now
    mine, digests, oldest = load(tree.root, 'passed.json').get(name, {}), {}, now
    for step in steps:
        was = mine.get(step)
        if was is None or not still(tree, step, was, digests, now):
            return None
        oldest = min(oldest, was['at'])
    return time.strftime('%a %H:%M', time.localtime(oldest))


def in_ci(env):
    return bool(env.get('CI') or env.get('GITHUB_ACTIONS'))


def still(tree, step, was, digests, now):
    """Whether a pass counts for `tree`. `digests` keeps what was computed."""
    if not 0 <= now - was['at'] < A_WEEK or was.get('options') != options(tree.root, step):
        return False
    dirs = tuple(was['directories'])
    if dirs not in digests:
        digests[dirs] = tree.digest(dirs)
    return digests[dirs] == was['inputs']


def gated(tree, wanted, roots, now=None, env=os.environ):
    """{preset: {test: the checkout}} of the tests that a gate in one of the checkouts `roots`
    passed on files that are the same in `tree`. `wanted`: {preset: the tests of interest}."""
    found, digests = {}, {}
    now = time.time() if now is None else now
    for root in () if in_ci(env) else roots:
        for steps in load(root, 'passed.json').values():
            for step, was in steps.items():
                preset = [*step.split(), ''][1]
                tests = set(was.get('tests', ())) & set(wanted.get(preset, ()))
                if tests and still(tree, step, was, digests, now):
                    found.setdefault(preset, {}).update(dict.fromkeys(tests, root))
    return found


# -- the times

def warmed(root, preset, name, seconds, env=os.environ):
    """Notes what the build from nothing of the tests of `name` on `preset` took, by `check.py
    warm`, with the load and jobs beside it as in beside.json. A file for each preset, as those are
    built by processes side by side."""
    data = load(root, 'warmed-%s.json' % preset)
    data[name] = [round(seconds, 1), [round(os.getloadavg()[1], 1), processors.build_jobs(env)]]
    save(root, 'warmed-%s.json' % preset, data)


def took(root, steps, loads=None, env=os.environ):
    """Notes the seconds of the steps that passed: [(step, seconds)]. `loads`: {step: the
    machine's load}, kept with the number of jobs in a file of its own, beside.json, whose lists
    are as long as those of times.json: another checkout's tools read that one too. The lint
    step's number of clang-tidy at a time is in tidy.json."""
    data, beside = load(root, 'times.json'), load(root, 'beside.json')
    tidied = load(root, 'tidy.json')
    for step, seconds in steps:
        kept = data.get(step, [])
        data[step] = [*kept, round(seconds, 1)][-KEPT:]
        was = beside.get(step, [])[-len(kept):] if kept else []
        beside[step] = [*[None] * (len(kept) - len(was)), *was, [
            round((loads or {}).get(step, 0), 1),
            processors.build_jobs(env)]][-KEPT:]
        if step == 'lint':
            was = tidied.get(step, [])[-len(kept):] if kept else []
            tidied[step] = [*was, processors.tidy_jobs(env)][-KEPT:]
    if steps:
        save(root, 'times.json', data)
        save(root, 'beside.json', beside)
        save(root, 'tidy.json', tidied)

"""What of `check.py gate` a branch's changes reach: the tests, targets and steps a gate
leaves out, each with the reason it prints.

`changed` is always gate.changed_since_main's set of paths from the root: committed since
main's merge base, uncommitted and untracked, a deleted or renamed file under its old name
too. It is None when git cannot tell; then nothing is left out. A README, a CHANGELOG and a
mutation spec are no code (NO_INPUT, as in `mutate.py --since`); everything else is."""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mutate.reasons import NO_INPUT  # noqa: E402

# The QUIC interop runner's cases (Docker, one at a time, 921 s) test quic_hq and
# hello_web_qns against other implementations: one compiler's build says all they can.
INTEROP = 'interop-runner'
INTEROP_PRESET = 'linux-gcc'
QUIC_PATH = ('libraries/net/quic/', 'libraries/net/http3/', 'tools/interop/',
             'examples/hello-web/qns/')

# Components every test, benchmark and executable of a build is made with, which no DEPS
# list names (cmake/vtr.cmake requires them itself).
IMPLICIT = ('tools/testing', 'tools/bench', 'hal/linux/allocators-hosted')


def code(files):
    return sorted(f for f in files if not NO_INPUT.search(f))


def under(files, *dirs):
    return [f for f in files if f.startswith(tuple(d.rstrip('/') + '/' for d in dirs))]


# -- the tests step

def interop_left_out(preset, changed):
    """Why a gate's tests on `preset` leave out the interop runner's cases, or None."""
    if preset != INTEROP_PRESET:
        return 'they run on %s alone' % INTEROP_PRESET
    if changed is None or under(code(changed), *QUIC_PATH):
        return None
    return "no code of the QUIC path (%s) changed since main's merge base" % ', '.join(
        d.rstrip('/') for d in QUIC_PATH)


TEST_LINE = re.compile(r'^\s*\d+/\d+ Test\s+#\d+: (\S+) .*?(\d+\.\d+) sec', re.M)


def slowest(ctest_output, count):
    """The `count` slowest tests of a ctest run: [(seconds, name)], slowest first."""
    times = [(float(secs), name) for name, secs in TEST_LINE.findall(ctest_output)]
    return sorted(times, key=lambda t: (-t[0], t[1]))[:count]


def near_limit(ctest_output, limits_of):
    """[(name, seconds, its limit)] of the tests that ended within the last quarter of their time
    limit, slowest first. `limits_of(names)` gives {name: limit or None} and takes a moment, so
    it is asked for those of some seconds alone (the shortest limit in the tree is 10)."""
    long = {name: secs for secs, name in slowest(ctest_output, None) if secs >= 5}
    limits = limits_of(list(long)) if long else {}
    return [(name, secs, limits[name]) for name, secs in long.items()
            if limits.get(name) and limits[name] * 3 / 4 < secs < limits[name]]


# -- the standalone step

def read(path):
    try:
        with open(path, encoding='utf-8', errors='replace') as f:
            return f.read()
    except OSError:
        return ''


def cmake_text(directory):
    """The text of every CMake file under `directory`, without its comments."""
    return re.sub(r'#.*', '', '\n'.join(
        read(os.path.join(d, f)) for d, _, files in os.walk(directory)
        for f in files if f == 'CMakeLists.txt' or f.endswith('.cmake')))


def tools_run(cdir, root):
    """The tools/ files a build of the component at `cdir` may run: those whose name its
    CMake files or cmake/'s hold, and what these import."""
    names = {}
    for d, dirs, files in os.walk(os.path.join(root, 'tools')):
        dirs[:] = [x for x in dirs if x not in ('tests', '__pycache__')]
        for f in files:
            names.setdefault(f, []).append(os.path.relpath(os.path.join(d, f), root))
    text = cmake_text(os.path.join(root, cdir)) + cmake_text(os.path.join(root, 'cmake'))
    todo = [p for f in set(re.findall(r'[\w.-]+', text)) & set(names) if '.' in f
            and f != 'CMakeLists.txt' for p in names[f]]
    found = set()
    while todo:
        path = todo.pop()
        if path in found:
            continue
        found.add(path)
        if path.endswith('.py'):
            for line in re.findall(r'^\s*(?:from|import)\s+(.+)', read(os.path.join(root, path)),
                                   re.M):
                for word in re.findall(r'\w+', line):
                    todo += names.get(word + '.py', [])
    return found


def standalone_why(cdir, requires, changed, root):
    """Why the standalone step of the component at `cdir` runs (one changed file and what
    it is to the build), or None when nothing it is for changed. `requires`: the
    directories of the components it requires, itself among them or not."""
    if changed is None:
        return 'git cannot tell what changed'
    files = code(changed)
    for f in under(files, cdir):
        return '%s changed' % f
    others = [d for d in tuple(requires) + IMPLICIT if d != cdir]
    for f in under(files, 'cmake', *others):
        if f.startswith('cmake/') or os.path.basename(f) == 'CMakeLists.txt' or \
                f.endswith('.cmake'):
            return '%s changed, which its configure reads' % f
    tools = [f for f in under(files, 'tools') if not under([f], *IMPLICIT)]
    # A deleted tool is in no directory listing: its name in a CMake file still counts.
    if tools:
        run = tools_run(cdir, root)
        text = cmake_text(os.path.join(root, cdir)) + cmake_text(os.path.join(root, 'cmake'))
        for f in tools:
            if f in run or (not os.path.exists(os.path.join(root, f))
                            and os.path.basename(f) in text):
                return '%s changed, which its build may run' % f
    return None


def changed_libraries(cdir, requires, changed):
    """The names of the components `cdir` requires whose code changed."""
    others = sorted({d for d in tuple(requires) + IMPLICIT if d != cdir})
    return [os.path.basename(d) for d in others if under(code(changed or ()), d)]


def ninja(build_dir, *args):
    p = subprocess.run(['ninja', '-C', build_dir, *args], capture_output=True, text=True)
    return p.stdout.splitlines() if p.returncode == 0 else []


ADD_TEST = re.compile(r'^add_test\((?:"([^"]+)"|\[=*\[(.+?)\]=*\]|([^\s"\[]+)) ', re.M)
EXECUTABLE = re.compile(r'^(?:vtr/([^/]+)/)?(\S+): \w+_EXECUTABLE_LINKER_')


class OwnWork:
    """What a configured standalone build of one component does for that component alone:
    `targets` (those `all` builds in its own directory, and what its tests declare or name
    elsewhere), `tests` (the names its own CMake files add), and `left_out`, how many
    programs of each required component are not built."""

    def __init__(self, targets, tests, left_out):
        self.targets, self.tests, self.left_out = targets, tests, left_out

    def note(self):
        total = sum(self.left_out.values())
        return '%d programs of %d required components not built or run (%s)' % (
            total, len(self.left_out), ', '.join(
                '%s %d' % (n, c) for n, c in sorted(self.left_out.items())))


def built_by(build_dir, target):
    """What the phony `target` builds in its own directory, without the directories below it, each
    of another component; None when ninja does not tell."""
    lines = ninja(build_dir, '-t', 'query', target)
    if '  input: phony' not in lines:
        return None
    first = lines.index('  input: phony') + 1
    last = lines.index('  outputs:') if '  outputs:' in lines else len(lines)
    built = [line.strip().removeprefix('|| ').removeprefix('| ') for line in lines[first:last]]
    return {t for t in built if not re.fullmatch(r'vtr/[^/]+/all', t)}


def of_directory(build_dir, name):
    """The targets of the component's directory in a preset's tree, those of its tests, benchmarks
    and examples; [] when ninja does not tell."""
    return sorted(built_by(build_dir, 'vtr/%s/all' % name) or ())


def own_work(build_dir):
    """The OwnWork of the standalone build configured in `build_dir`, or None when ninja
    or ctest's files do not tell (then everything is built)."""
    targets = built_by(build_dir, 'all')
    listing = ninja(build_dir, '-t', 'targets', 'all')
    try:
        with open(os.path.join(build_dir, 'CTestTestfile.cmake'), encoding='utf-8') as f:
            tests_file = f.read()
    except OSError:
        tests_file = None
    if not listing or tests_file is None or targets is None:
        return None
    known = {line.rpartition(': ')[0] for line in listing}
    # A test here may need another component's program: the target its build-target label
    # names, or a file of the build its command names.
    named = re.findall(r'build-target:([^";]+)', tests_file)
    named += [os.path.relpath(p, os.path.realpath(build_dir)) for p in
              re.findall(r'"(%s/[^"]+)"' % re.escape(os.path.realpath(build_dir)), tests_file)]
    targets |= {t for t in named if t in known}
    tests = sorted({a or b or c for a, b, c in ADD_TEST.findall(tests_file)})
    needed = set(ninja(build_dir, '-t', 'inputs', *sorted(targets))) if targets else set()
    left_out = {}
    for line in listing:
        m = EXECUTABLE.match(line)
        path = line.rpartition(': ')[0]
        if m and m.group(1) and path not in needed and path not in targets and \
                m.group(2) not in targets:
            left_out[m.group(1)] = left_out.get(m.group(1), 0) + 1
    return OwnWork(sorted(targets), tests, left_out)


# -- gate --changed

# Changes that may reach every component, whatever its CMake files name.
EVERYTHING = ('cmake', 'tools/testing', 'tools/bench', 'tests/freestanding')
TREE_FILES = ('CMakeLists.txt', 'CMakePresets.json')
# A component's directories no freestanding image is linked from.
NOT_LINKED = ('tests', 'benchmarks', 'examples', 'fuzz')


class Reach:
    """What a branch's `changed` files reach. `owner(path)`: the (name, directory) of the
    component a file belongs to, None for one that belongs to none. `components` maps each
    changed component's name to (directory, its changed files)."""

    def __init__(self, changed, owner):
        self.components = {}
        for f in sorted(changed):
            found = owner(f)
            if found:
                self.components.setdefault(found[0], (found[1], []))[1].append(f)
        files = code(changed)
        self.everywhere = under(files, *EVERYTHING) + [f for f in files if f in TREE_FILES]

    def tests_left_out(self, name):
        """Why NAME's tests are left out, or None when they run."""
        if self.everywhere or code(self.components[name][1]):
            return None
        return 'only its documents or mutation specs changed'

    def probe_left_out(self, names):
        """Why the freestanding link probe is left out, or None when it runs."""
        if self.everywhere:
            return None
        for n in names:
            cdir, files = self.components[n]
            if set(code(files)) - set(under(files, *[cdir + '/' + d for d in NOT_LINKED])):
                return None
        return 'only documents and %s changed, which no image links' % (
            ', '.join(d + '/' for d in NOT_LINKED))


def list_some(names, most=12):
    names = sorted(names)
    more = ' and %d more' % (len(names) - most) if len(names) > most else ''
    return ', '.join(names[:most]) + more

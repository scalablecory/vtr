"""What `usage.py refresh NAME` does before it syncs the guide: formats the component's examples,
builds them on the presets that compare their outputs (linux-gcc; linux-clang for an output that
only Clang's program prints; windows-clang for a Windows backend) and writes those outputs from a
run. The commands are those of the tests that compare the outputs, as ctest gives them, so that a
driver, an argument or an exit status is not said twice."""
import json
import pathlib
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import run_example  # noqa: E402

LINUX = ('linux-gcc', 'linux-clang')  # each writes the outputs that no preset before it compares
WINDOWS = 'windows-clang'  # used when neither of LINUX compares an output of the component
SOURCES = ('.cpp', '.hpp')  # what lint formats
LIMIT = 60  # seconds for a run whose test has no TIMEOUT


def properties(test):
    return {p['name']: p['value'] for p in test.get('properties', ())}


def runs(tests, examples):
    """[(the expected output, run_example.py's command, its test's properties)] of ctest's
    tests whose expected output is under the directory `examples`: those that need another's
    files (a fixture) last."""
    out = []
    for t in tests:
        command = t.get('command', [])
        if '--' not in command or not any(w.endswith('run_example.py') for w in command):
            continue
        expected = pathlib.Path(command[command.index('--') - 1])
        if examples in expected.parents:
            out.append((expected, command, properties(t)))
    return sorted(out, key=lambda r: 'FIXTURES_REQUIRED' in r[2])


def write_output(expected, command, props, out):
    """Runs one example and writes what it printed, with each `...` that still has its place, and
    says which has not. Whether that went well."""
    before = run_example.read(expected)
    at = next(i for i, w in enumerate(command) if w.endswith('run_example.py'))
    command = command[:at + 1] + ['--write'] + command[at + 1:]
    try:
        p = subprocess.run(command, cwd=props.get('WORKING_DIRECTORY'), text=True,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           timeout=props.get('TIMEOUT', LIMIT))
    except subprocess.TimeoutExpired as e:
        out('usage: %s: its example ran for more than %d s' % (expected.name, e.timeout))
        return False
    if p.returncode:
        out(p.stdout.rstrip('\n'))
        out('usage: %s: not written' % expected.name)
        return False
    if run_example.read(expected) != before:
        out('usage: %s is new: read it before you commit it' % expected)
    for line in p.stdout.splitlines():
        if line.startswith(run_example.LOST):
            out(line)
    return True


def call(command, cwd):
    return subprocess.run(command, cwd=cwd).returncode


def listed(root, preset):
    """ctest's tests in the preset's build tree."""
    p = subprocess.run(['ctest', '--show-only=json-v1'], cwd=root / 'build' / preset,
                       check=True, capture_output=True, text=True)
    return json.loads(p.stdout)['tests']


def outputs(root, preset, names, out=print, run=call, tests=listed):
    """`usage.py output`: builds the tests `names` of `preset` and writes the expected output of
    each from its program. Whether each is written; none is when one of them is no such test."""
    of_name = {t['name']: t for t in tests(root, preset)}
    found = {n: runs([of_name[n]], pathlib.Path(root)) for n in names if n in of_name}
    wrong = [n for n in names if not found.get(n)]
    if wrong:
        out('usage: nothing written: on %s no test that compares an output with a file of the tree '
            '(vtr_example\'s, NAME_runs) is: %s' % (preset, ', '.join(wrong)))
        return False
    labels = [l for n in names for l in properties(of_name[n]).get('LABELS', ())]
    targets = sorted({l.partition(':')[2] for l in labels if l.startswith('build-target:')})
    if targets and run([sys.executable, 'tools/check.py', 'build', '-p', preset,
                        ','.join(targets)], root):
        return False
    return all([write_output(*r, out) for n in names for r in found[n]])


def programs_of(it, examples):
    """{an expected output: the programs to build for it}, from the preset's CMake files (a
    cmake_tests interpreter)."""
    out = {}
    for name in it.tests:
        words = it.words[name]
        if '--' in words and any(w.endswith('run_example.py') for w in words):
            expected = pathlib.Path(words[words.index('--') - 1])
            if examples in expected.parents:
                out.setdefault(expected, set()).update(it.wrapped[name])
    return out


def programs(read, examples):
    """[(preset, programs_of it)]: which preset writes which output of these examples, each
    output once. `read` gives a preset's cmake_tests interpreter. Empty when none does."""
    out, done = [], set()
    for preset in LINUX:
        new = {e: t for e, t in programs_of(read(preset), examples).items() if e not in done}
        if new:
            out.append((preset, new))
            done.update(new)
    if not out:
        new = programs_of(read(WINDOWS), examples)
        out = [(WINDOWS, new)] if new else []
    return out


def refresh(root, d, builds, out=print, run=call, tests=listed):
    """Formats, builds and runs the examples of the component in directory d; `builds` is what
    programs() gives for them. Whether each step went well; nothing follows one that did not,
    but every example of a preset is run."""
    root, examples = pathlib.Path(root), pathlib.Path(d) / 'examples'
    check = [sys.executable, 'tools/check.py']
    # Relative to the root: lint passes over a file that it is given by its absolute path.
    sources = [f.relative_to(root).as_posix() for f in sorted(examples.rglob('*'))
               if f.suffix in SOURCES]
    if sources and run(check + ['lint', '--fix', '--format-only'] + sources, root):
        return False
    if not builds:
        out('usage: no example of %s has an output that %s compares' %
            (d, ' or '.join(LINUX + (WINDOWS,))))
        return not sources
    for preset, outputs in builds:
        targets = sorted(set().union(*outputs.values()))
        if run(check + ['build', '-p', preset, ','.join(targets)], root):
            return False
        if not all([write_output(*r, out) for r in runs(tests(root, preset), examples)
                    if r[0] in outputs]):
            return False
    return True

"""What `usage.py refresh NAME` does before it syncs the guide: formats the component's examples,
builds them on the preset that compares their outputs (linux-gcc; windows-clang for a Windows
backend) and writes those outputs from a run. The commands are those of the tests that compare the
outputs, as ctest gives them, so that a driver, an argument or an exit status is not said twice."""
import json
import pathlib
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import run_example  # noqa: E402

PRESETS = ('linux-gcc', 'windows-clang')  # the first that has a component's examples is used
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
    """Runs one example and writes what it printed; one with `...` in its output is compared
    instead. Whether that went well."""
    before = run_example.read(expected)
    by_hand = before is not None and run_example.ANY in before
    if not by_hand:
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
        out('usage: %s: %s' % (expected.name, 'it holds `%s`: edit it by hand' % run_example.ANY
                               if by_hand else 'not written'))
        return False
    if not by_hand and run_example.read(expected) != before:
        out('usage: %s is new: read it before you commit it' % expected)
    return True


def call(command, cwd):
    return subprocess.run(command, cwd=cwd).returncode


def listed(root, preset):
    """ctest's tests in the preset's build tree."""
    p = subprocess.run(['ctest', '--show-only=json-v1'], cwd=root / 'build' / preset,
                       check=True, capture_output=True, text=True)
    return json.loads(p.stdout)['tests']


def targets_of(it, examples):
    """The programs to build, from the preset's CMake files (a cmake_tests interpreter)."""
    out = set()
    for name in it.tests:
        words = it.words[name]
        if '--' in words and any(w.endswith('run_example.py') for w in words) and \
                examples in pathlib.Path(words[words.index('--') - 1]).parents:
            out.update(it.wrapped[name])
    return sorted(out)


def programs(read, examples):
    """(preset, targets_of it): the first of PRESETS that compares an output of these examples.
    `read` gives a preset's cmake_tests interpreter. No targets when none does."""
    for preset in PRESETS:
        targets = targets_of(read(preset), examples)
        if targets:
            return preset, targets
    return PRESETS[0], []


def refresh(root, d, preset, targets, out=print, run=call, tests=listed):
    """Formats, builds and runs the examples of the component in directory d; `targets` are
    their programs on `preset`. Whether each step went well; nothing follows one that did not, but
    every example is run."""
    root, examples = pathlib.Path(root), pathlib.Path(d) / 'examples'
    check = [sys.executable, 'tools/check.py']
    # Relative to the root: lint passes over a file that it is given by its absolute path.
    sources = [f.relative_to(root).as_posix() for f in sorted(examples.rglob('*'))
               if f.suffix in SOURCES]
    if sources and run(check + ['lint', '--fix', '--format-only'] + sources, root):
        return False
    if not targets:
        out('usage: no example of %s has an output that %s compares' % (d, ' or '.join(PRESETS)))
        return not sources
    if run(check + ['build', '-p', preset, ','.join(targets)], root):
        return False
    return all([write_output(*r, out) for r in runs(tests(root, preset), examples)])

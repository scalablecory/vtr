"""Which examples tools/usage/careless.py runs, and what must be there before: each example with
its test, its sources and its component; those that a change reached; their programs, built; and
what the tests that they build on have made."""
import json
import os
import pathlib
import re
import subprocess
import sys
import typing

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import cmake_tests  # noqa: E402
import merge_base  # noqa: E402


class Unready(Exception):
    """Nothing can be run: why."""


class Example(typing.NamedTuple):
    command: list  # of its test
    where: str  # the directory that the test runs in
    targets: tuple = ()  # what the test needs built
    needs: tuple = ()  # the tests that make its input, and those that make theirs
    sources: frozenset = frozenset()  # from the root of the tree
    directory: str = ''  # of its component


def below_root(paths):
    """Those of the paths that lie in the tree, build/ apart, from its root."""
    found = set()
    for path in paths:
        if os.path.isabs(path) and ROOT in pathlib.Path(path).parents:
            path = os.path.relpath(path, ROOT)
            if not path.startswith('build' + os.sep):
                found.add(path)
    return frozenset(found)


def from_ctest(described, sources, dirs):
    """({example: Example}, {test: its build targets}) from ctest's own description of a preset,
    {target: its source paths} and {test: the directory that adds it}."""
    tests, makers = {}, {}
    for test in described['tests']:
        tests[test['name']] = {p['name']: p['value'] for p in test.get('properties', [])}
        for fixture in tests[test['name']].get('FIXTURES_SETUP', []):
            makers.setdefault(fixture, []).append(test['name'])

    def built(name):
        return tuple(label.removeprefix('build-target:')
                     for label in tests[name].get('LABELS', [])
                     if label.startswith('build-target:'))

    def needed(name, seen):
        for fixture in tests[name].get('FIXTURES_REQUIRED', []):
            for maker in makers.get(fixture, []):
                if maker not in seen:
                    needed(maker, seen)
                    seen.append(maker)
        return seen

    found = {}
    for test in described['tests']:
        name = test['name'].removesuffix('_runs')
        if name == test['name'] or 'command' not in test:
            continue
        found[name] = Example(test['command'],
                              tests[test['name']].get('WORKING_DIRECTORY', '.'),
                              built(test['name']), tuple(needed(test['name'], [])),
                              below_root(sources.get(name) or ()), dirs.get(test['name'], ''))
    return found, {name: built(name) for name in tests}


def of_preset(preset):
    """from_ctest() for a preset as it is configured."""
    out = subprocess.run(['ctest', '--test-dir', ROOT / 'build' / preset, '--show-only=json-v1'],
                         capture_output=True, text=True)
    if out.returncode:
        raise Unready('build/%s is not configured: cmake --preset %s' % (preset, preset))
    known = cmake_tests.interpret(preset)
    return from_ctest(json.loads(out.stdout), known.sources, cmake_tests.dirs_of(known))


def sources():
    """The sources of the examples of all components, whether a test runs them or not."""
    out = merge_base.git(str(ROOT), 'ls-files', '--', 'hal/**/examples/*.cpp',
                         'libraries/**/examples/*.cpp')
    return frozenset(out.stdout.splitlines())


def changed_since(revision):
    """The files that differ from a revision in the working tree, new ones among them."""
    changed = merge_base.git(str(ROOT), 'diff', '--name-only', '--no-renames', revision, '--')
    new = merge_base.git(str(ROOT), 'ls-files', '--others', '--exclude-standard')
    if changed.returncode:
        raise Unready('no revision ' + revision)
    return frozenset((changed.stdout + new.stdout).splitlines())


def of_components(known, names, changed=None):
    """The examples of components, by the names of their directories; with `changed`, those of
    which the source, the driver or the expected output is among these files. A changed file of
    `examples/` that belongs to no example alone, a header or a helper, is every example's."""
    chosen = set()
    for component in names:
        its = {n: e for n, e in known.items() if e.directory.endswith('/' + component)}
        if changed is None:
            chosen.update(its)
            continue
        files = {n: e.sources | below_root(e.command) for n, e in its.items()}
        directory = {e.directory + '/examples/' for e in its.values()}
        beside = {f for f in changed if f.startswith(tuple(directory))} if directory else set()
        if beside - frozenset().union(*files.values()):
            chosen.update(its)
        chosen.update(n for n, of in files.items() if of & changed)
    return chosen


def build(preset, targets):
    """Builds the programs, so that none is missing, older than its source, or what a mutation
    run has left: check.py refuses while one runs."""
    if not targets:
        return
    out = subprocess.run([sys.executable, str(ROOT / 'tools' / 'check.py'), 'build', '-p', preset,
                          ','.join(sorted(targets))], stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, text=True)
    if out.returncode:
        raise Unready('the examples do not build:\n' + out.stdout.rstrip())


def make_inputs(preset, needs):
    """Runs the tests that make other tests' input, in the order given. Returns those that
    failed."""
    failed = []
    for name in needs:
        out = subprocess.run(['ctest', '--test-dir', ROOT / 'build' / preset, '-R',
                              '^%s$' % re.escape(name)], stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL)
        if out.returncode:
            failed.append(name)
    return failed

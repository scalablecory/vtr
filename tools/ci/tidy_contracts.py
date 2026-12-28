"""Explicit CTest compiler contracts cover sources outside the compile database."""
import json
import os
import subprocess
from functools import lru_cache


@lru_cache(maxsize=None)
def dependency_dirs(bdir, definer):
    """Compiler fixtures depend on their component's declared transitive headers."""
    with open(os.path.join(bdir, 'vtr-manifest.json')) as stream:
        components = {c['name']: c for c in json.load(stream)}
    owner = next((c['name'] for c in components.values()
                  if os.path.realpath(c['dir']) == os.path.realpath(definer)), None)
    if owner is None:
        raise ValueError('compiler contract has no component manifest owner: ' + definer)
    seen = set()
    def visit(name):
        if name not in seen:
            seen.add(name)
            for dep in components[name]['deps']:
                visit(dep)
    visit(owner)
    return [components[name]['dir'] for name in sorted(seen)]


def dependency_fingerprint(test, bdir, definer, fingerprint, stat):
    labels = next((p['value'] for p in test.get('properties', []) if p['name'] == 'LABELS'), [])
    if not any(l.startswith('compiler-contract:') for l in labels):
        return None
    working_dir = next((p['value'] for p in test.get('properties', [])
                        if p['name'] == 'WORKING_DIRECTORY'), bdir)
    responses = [os.path.realpath(os.path.join(working_dir, a[1:]))
                 for a in test.get('command', []) if a.startswith('@')]
    return ([(d, fingerprint(d)) for d in dependency_dirs(bdir, definer)],
            [(f, stat(f)) for f in responses])


def absent(bdir, sources):
    """[(source, path)] of SOURCES (repository-relative) absent from BDIR's compile
    database, PATH its real path."""
    with open(os.path.join(bdir, 'compile_commands.json')) as stream:
        compiled = {os.path.realpath(os.path.join(e['directory'], e['file']))
                    for e in json.load(stream)}
    root = os.path.dirname(os.path.dirname(bdir))
    out = []
    for source in sources:
        path = os.path.realpath(os.path.join(root, source))
        if path not in compiled:
            out.append((source, path))
    return out


def owners_of(path, tests):
    """The tests taking PATH as an absolute argument: those that compile it themselves."""
    return [t for t in tests if path in
            [os.path.realpath(a) for a in t.get('command', []) if os.path.isabs(a)]]


def required(bdir, sources, tests):
    """The names of the tests that compile SOURCES absent from BDIR's compile database:
    ast_sources' prerequisite, every test taking one of them as an argument."""
    return {t['name'] for _, path in absent(bdir, sources) for t in owners_of(path, tests)}


def ast_sources(bdir, sources, test_units, ledger):
    """Return AST sources and the count of current, passed compiler contract tests.

    A source absent from the database requires every test taking that source as an
    argument to declare ownership with a compiler-contract label. The normal test stage
    executes these tests; its dependency-aware ledger must be current before tidy.
    """
    missing = absent(bdir, sources)
    if not missing:
        return sources, 0
    result = subprocess.run(['ctest', '--show-only=json-v1'], cwd=bdir,
                            capture_output=True, text=True)
    if result.returncode:
        raise ValueError('cannot read compiler contract test metadata in ' + bdir)
    tests = json.loads(result.stdout)['tests']
    fingerprints = dict(test_units('linux-clang', []) or [])
    covered = set()
    for source, path in missing:
        owners = owners_of(path, tests)
        if not owners:
            raise ValueError('no compile command or compiler contract for ' + source)
        for test in owners:
            labels = next((p['value'] for p in test.get('properties', [])
                           if p['name'] == 'LABELS'), [])
            declarations = {os.path.realpath(l.split(':', 1)[1]) for l in labels
                            if l.startswith('compiler-contract:')}
            if path not in declarations:
                raise ValueError('missing or mismatched compiler contract label for ' + source)
            name = test['name']
            fp = fingerprints.get(name)
            if (fp is None or not ledger.done(name, fp) or
                    ledger.data.get(name, {}).get('outcome') != 'passed'):
                raise ValueError('compiler contract not current: ' + name + '; run linux-clang')
            covered.add(name)
    return [s for s in sources if s not in {source for source, _ in missing}], len(covered)

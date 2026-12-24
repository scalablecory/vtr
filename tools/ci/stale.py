"""The tests whose program is older than its build says, for `run.py ctest`: after a build
that failed for some targets (`cmake --build ... -- -k 0`), their programs of an earlier
build are still there, and pass.

One dry run (`ninja -n`) over every selected test's targets answers for a tree that is up to
date. Only when it does not, a dry run for each target says which tests are concerned."""
import concurrent.futures
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import check  # noqa: E402

JOBS = 8
OLD_MANIFEST = 'a CMake file is newer than build.ninja: configure and build'


def steps(targets, bdir):
    """What the build would still do for `targets` (everything, when None): [reason]."""
    return check.stale_steps(None, sorted(targets or ()), bdir)


def manifest_is_old(bdir):
    """Whether the build would configure first; ninja's dry run then ends there and says
    nothing of the programs."""
    p = subprocess.run(['ninja', '-C', bdir, '-n', 'build.ninja'], capture_output=True,
                       text=True)
    return p.returncode != 0 or 'no work to do' not in p.stdout


def targets_of(test, bdir):
    """The build targets that a test of ctest's JSON needs; None for the whole tree."""
    props = {p['name']: p['value'] for p in test.get('properties', ())}
    return check.test_build_targets(test.get('command') or [], props, bdir)


def stale_tests(tests, bdir):
    """{name: why} of the `tests` (ctest's JSON) that the tree at `bdir` is not built for."""
    needs = {t['name']: targets_of(t, bdir) for t in tests}
    needs = {name: None if n is None else frozenset(n) for name, n in needs.items()
             if n is None or n}
    if not needs:
        return {}
    if manifest_is_old(bdir):
        return dict.fromkeys(needs, OLD_MANIFEST)
    whole = None in needs.values()
    if not steps(None if whole else frozenset().union(*needs.values()), bdir):
        return {}
    with concurrent.futures.ThreadPoolExecutor(JOBS) as pool:
        kinds = list(set(needs.values()))
        why = dict(zip(kinds, pool.map(lambda n: steps(n, bdir), kinds)))
    return {name: why[n][0] for name, n in needs.items() if why[n]}

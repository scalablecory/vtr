"""Which of the files that changed during a run one of its oracles reads, so that the warning names
these alone: while a run goes on, work on other files is allowed.

What an oracle reads is what the record of runs has for it (tools/ci/history/fingerprint.py): of a
test, what its programs are built from, its script and what that imports, and the files beside it;
of a command, the files that it names and the Python that these import. A file that a program finds
by a name it computes is missed, which is why the others are counted. Any CMake file may change
what a test is built from. What cannot be told counts as read."""
import os
import sys

from . import since

CMAKE = ('CMakeLists.txt', '.cmake', 'CMakePresets.json')


def state_of(root):
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    from ci.history import fingerprint
    return fingerprint.State(root)


def read_by(entries, paths, root, preset, state=state_of):
    """Those of `paths` (from `root`) that an oracle of `entries` reads, or may read."""
    paths = set(paths)
    try:
        now = state(root)
        read = {p for p in paths if p not in now.files}  # one that is gone: nobody can tell
        for m in entries:
            if m.get('cmd'):
                calls = since.check_py_tests(since.cmd_words(m['cmd']))[0]
                read |= now.cmd_inputs(m['cmd'])
            else:
                calls = [(m['test'].split(','), None)]
            for names, on in calls:
                read |= {p for p in paths if p.endswith(CMAKE)}
                for name in filter(None, names):
                    inputs = now.of(on or m.get('preset') or preset).inputs(name)
                    if inputs is None or inputs[2]:
                        return paths
                    read |= inputs[0]
    except Exception:  # noqa: BLE001  a warning too many is better than a run that fails here
        return paths
    return paths & read

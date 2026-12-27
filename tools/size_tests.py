"""Which tests of other components compare a size or a count of a program that a changed component
is in: `merge.py tests` and `check.py gate` run them beside the changed component's own.

Such a test fails when a library below it grows, and only then: `dns-windows`' resolver took 152
bytes more, and an example of `net-windows`, which had not changed, failed on main for hours. They
are known by their names (NAME): an example that prints what a call costs, the coroutine frames
against their budgets, the instructions of a benchmark (counts.json), a README's table of sizes.

A change of `core` reaches every one of them: MOST on each preset run, first those of the components
whose CMake files name a changed one, and the others are named with their command. What reaches
what is preset_reach.py's answer, from the sources and the CMake files, 2 to 3 s a preset. Of
linux-clang's 36 all took 3 minutes to compile anew and to run, with 3 jobs at a load of 8 to 16
(2026-12-26): MOST of them, a minute."""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cmake_tests  # noqa: E402
import own_tests  # noqa: E402
import preset_reach  # noqa: E402

NAME = re.compile(r'_cost_runs$|_frames$|_bench_counts$|_size_table$')
MOST = 12


def of(changed, presets, root, seen):
    """({preset: (the tests to run, those left for a command)}, {preset: why it is not known}).
    `changed`: the changed files; `seen`: {preset: the tests that run anyway}."""
    known = own_tests.components(root)
    parts = tuple('%s/%s/' % (d, part) for d in known.values() for part in ('include', 'src'))
    files = {f for f in changed if f.startswith(parts)}
    if not files:
        return {}, {}
    listed = subprocess.run(['git', 'ls-files', '-co', '--exclude-standard', '-z'], cwd=root,
                            capture_output=True, text=True, check=True).stdout
    reached = preset_reach.users(root, {f for f in listed.split('\0') if f}, files)
    mine = {n for n, d in known.items() if any(f.startswith(d + '/') for f in files)}
    out, unknown = {}, {}
    for preset in presets:
        try:
            it = cmake_tests.interpret(preset, root)
        except own_tests.UNREADABLE as e:
            unknown[preset] = str(e)[:160]
            continue
        tests = [t for t in preset_reach.reached(it, reached) if NAME.search(t) and
                 t not in seen.get(preset, ())]
        dirs = cmake_tests.dirs_of(it, root)
        own = set().union(*(own_tests.of(dirs, n, known[n], known) for n in mine))
        near = {t: bool(mine & deps(os.path.join(root, dirs[t]))) for t in tests}
        tests = sorted(set(tests) - own, key=lambda t: (not near[t], t))
        if tests:
            out[preset] = tests[:MOST], tests[MOST:]
    return out, unknown


def deps(directory):
    """The component names in the CMakeLists.txt of `directory`."""
    try:
        with open(os.path.join(directory, 'CMakeLists.txt'), encoding='utf-8') as f:
            return set(re.findall(r'[\w-]+', re.sub(r'#.*', '', f.read())))
    except OSError:
        return set()


def left(preset, some, later):
    """The line that names what MOST left out."""
    return '[skip] sizes %s: %d of %d tests that compare a size of a program with the change in ' \
           'it (%d run): tools/check.py test -p %s %s' % (
               preset, len(later), len(some) + len(later), len(some), preset, ','.join(later))

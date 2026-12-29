"""Which tests are a component's: `check.py gate`, `check.py test --component-set` and
`merge.py tests` ask here, so that one that says "passed" ran what the others count.

A component's tests are those that its own CMake files add, in its directory or below it, and of
those that no component adds (the root CMakeLists.txt, tests/) the ones that have its name first:
web_match_qemu is a test of `web`, http_exceptions_qemu one of `http`. Of two names that fit, the
longer one has the test."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cmake_tests  # noqa: E402  the CMake files' tests, without a configure
import registry  # noqa: E402  cmake/registry.json

TOPS = tuple('libraries/' + a for a in registry.AREAS) + tuple(
    'hal/' + b for b in registry.HAL_BACKENDS) + ('hal',) + registry.APPLICATION_TOPS
UNREADABLE = (cmake_tests.Unsupported, OSError, ValueError, KeyError, IndexError)
# The script that opens a page in a headless browser (tools/browser/run_page.py).
PAGE_SCRIPT = 'tools/browser/run_page.py'


def components(root):
    """{name: directory} of every component below `root`."""
    found = {}
    for top in TOPS:
        base = os.path.join(root, top)
        for name in sorted(os.listdir(base)) if os.path.isdir(base) else ():
            if name not in found and os.path.isfile(os.path.join(base, name, 'CMakeLists.txt')):
                found[name] = top + '/' + name
    return found


def below(path, directory):
    return path == directory or path.startswith(directory + '/')


def named_for(test, names):
    """The component of `names` that the test's name begins with, or None."""
    fits = [n for n in names if (test + '_').startswith(n.replace('-', '_') + '_')]
    return max(fits, key=len, default=None)


def of(dirs, name, directory, known):
    """The tests among `dirs`, {test: the directory whose CMake files add it}, of the component
    `name` in `directory`. `known`: components' answer."""
    tops = set(known.values())

    def nobody_s(path):
        while path and path not in tops:
            path = os.path.dirname(path)
        return not path
    outside = {d: nobody_s(d) for d in set(dirs.values())}
    return {t for t, d in dirs.items() if below(d, directory) or
            outside[d] and named_for(t, known) == name}


def elsewhere(name, directory, presets, others, known, read):
    """[(preset, its tests)] of the component's tests that none of `presets` has, each with the
    first of `others` that has it. `read(preset)`: cmake_tests.test_dirs of it."""
    seen = set().union(*(of(read(p), name, directory, known) for p in presets))
    found = []
    for preset in others:
        new = of(read(preset), name, directory, known) - seen
        if new:
            found.append((preset, sorted(new)))
            seen |= new
    return found


def opens_a_page(command):
    return any(str(a).endswith(PAGE_SCRIPT) for a in command)

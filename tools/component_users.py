"""`check.py list --users NAME`: the tests of the compositions that a component is in (the simulated
twins, the programs of a host, the images), as commands to run before its gate, which runs only the
component's own tests. What is in a program is preset_reach.py's answer, from the sources and the
CMake files; nothing is configured or built.

A library like `arena` is in 200 tests of one twin alone. So every test that has the component's
name in its own is listed, each script test that plays the component's peer, and of the others one
for each program: the one with the shortest name. A test that is on two presets is named on the
first.

A script that plays the peer (`class DnsServer`, `def mdns_probes`) counts the messages of the
component on the wire, and fails when it sends one more, whatever its test is called:
hello_web_now_linux was red for two hours after a change to `dns` that no list named it for.

`check.py test --users NAME` (users_tests) runs those of the presets that it is given."""
import os
import re
import subprocess
import sys

import cmake_tests
import own_tests
import preset_reach

# This machine's programs, then the images, then Windows, whose tests take another compiler.
PRESETS = ('linux-gcc', 'kvm-x86_64', 'qemu-aarch64', 'qemu-aarch64-kernel', 'qemu-cortex-m',
           'qemu-riscv32', 'windows-clang')
# What a gate's other steps do, or what does not run the program: the link probe, the tables of an
# image, the sizes, what must not compile, the numbers and the runs against other projects.
OTHERS = ('freestanding_link_probe', '_unwind_tables', '_footprint', '_refused', '_bench',
          'interop', 'tlsfuzzer', '_size_table', '_cost_')


def composition(directory):
    """Whether tests that `directory` adds are of programs put together of several libraries."""
    return directory in ('', '.') or (directory + '/').startswith(('examples/', 'platforms/',
                                                                   'tests/'))


def plays_peer(text, name):
    """Whether the Python file `text` has a class or function of its own that is named for the
    component, but for the tests of a unittest file."""
    words = re.split('[-_]', name)
    return bool(re.search(r'^[ \t]*(?:class|def) +(?!test_)\w*?(?:(?<![a-z])%s|%s)(?![a-z])' % (
        '_'.join(words), ''.join(w.capitalize() for w in words)), text, re.M))


def peers(it, tests, name):
    """Those of `tests` whose script plays the component's peer."""
    known = {}

    def plays(path):
        if path not in known:
            with open(path, encoding='utf-8', errors='replace') as f:
                known[path] = plays_peer(f.read(), name)
        return known[path]
    return [t for t in tests if any(w.endswith('.py') and os.path.isfile(w) and plays(w)
                                    for w in it.words.get(t, ()))]


def chosen(tests, name, program):
    """The tests to run of `tests`: `program(test)` says what one runs."""
    word = '_%s_' % name.replace('-', '_')
    named = [t for t in tests if word in '_%s_' % t]
    first = {}
    for t in sorted(set(tests) - set(named), key=lambda t: (len(t), t)):
        first.setdefault(program(t), t)
    has = {program(t) for t in named}
    return sorted([*named, *(t for p, t in first.items() if p not in has)])


def of(name, directory, root, presets=PRESETS):
    """([(preset, the tests to run, how many tests have the component)], [(preset, why it is not
    known)]) of the component `name` in `directory`."""
    listed = subprocess.run(['git', 'ls-files', '-co', '--exclude-standard', '-z'], cwd=root,
                            capture_output=True, text=True, check=True).stdout
    tracked = {f for f in listed.split('\0') if f}
    files = preset_reach.users(root, tracked, [
        f for f in tracked if f.startswith((directory + '/include/', directory + '/src/'))])
    out, unknown, seen = [], [], set()
    for preset in presets:
        try:
            it = cmake_tests.interpret(preset, root)
            dirs = cmake_tests.dirs_of(it, root)
        except own_tests.UNREADABLE as e:
            unknown.append((preset, str(e)[:160]))
            continue
        tests = [t for t in preset_reach.reached(it, files) if t not in seen and
                 composition(dirs[t]) and not own_tests.below(dirs[t], directory) and
                 not any(o in t for o in OTHERS)]
        seen.update(tests)
        if tests:
            ones = chosen(tests, name, lambda t: frozenset(
                p for p in preset_reach.programs(it, t) if p in it.sources) or t)
            out.append((preset, sorted({*ones, *peers(it, tests, name)}), len(tests)))
    return out, unknown


def users_tests(preset, name, directory, root):
    """`check.py test --users NAME`: the preset's tests of the compositions that the component is
    in, and says what it leaves; None after saying why they are not known."""
    found, unknown = of(name, directory, root, (preset,))
    for _, why in unknown:
        print('[FAIL] --users: tools/cmake_tests.py cannot read %s: %s' % (preset, why))
        return None
    tests, count = next(((tests, count) for _, tests, count in found), ([], 0))
    print('[note] --users %s: %d of the %d tests of %s that have it: one of each program, those '
          'with its name in theirs and those that play its peer; tools/check.py list --users %s '
          'has those of the other presets' % (name, len(tests), count, preset, name) if tests else
          '[skip] --users: no composition on %s has %s; tools/check.py list --users %s has the '
          'other presets' % (preset, name, name))
    return tests


def show(name, directory, root):
    """Prints them; the exit status."""
    found, unknown = of(name, directory, root)
    for preset, why in unknown:
        print('[INCOMPLETE] %s: %s' % (preset, why), file=sys.stderr)
    for preset, tests, count in found:
        print('tools/check.py test -p %s %s%s' % (preset, ','.join(tests), '' if len(
            tests) == count else '  # of %d' % count))
    if not found:
        print('no composition has %s' % name, file=sys.stderr)
    elif any(len(tests) < count for _, tests, count in found):
        print('(one test of each program, each with %r in its name and each whose script plays its '
              'peer; all: tools/check.py affected-tests HEADER -p PRESET --names)' % name,
              file=sys.stderr)
    # web-server's two tests with a client in them no longer compiled, and this named the fridge.
    print('tools/check.py test --dependents %s -p %s  # the tests of other libraries, none of them '
          'above' % (name, 'windows-clang' if directory.startswith('hal/windows/') else
                     'linux-gcc'))
    return 1 if unknown or not found else 0

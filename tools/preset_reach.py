"""Which tests of every preset, configured here or not, a header reaches: `check.py affected-tests
HEADER -p all`, and what a gate says of a changed testing/ header.

tools/reach.py answers for one configured preset from its build.ninja. This reads the sources'
#includes and the CMake files instead (cmake_tests.py), so it needs no build tree: a test counts
when one of the programs that its command or its labels name, or a library that such a program
links, has a source that includes the header. A header that a program is given by name (a macro), or
that is generated, is not followed: `affected-tests -p PRESET` does that."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cmake_tests  # noqa: E402
from mutate import includes  # noqa: E402

ALIAS = 'vtr::'


def users(root, tracked, headers):
    """The files of `tracked` that include one of `headers`, themselves included."""
    graph, into = includes.Includes(root, tracked), {}
    for f in tracked:
        if f.endswith(includes.SOURCES + includes.HEADERS):
            for g in graph.included(f):
                into.setdefault(g, []).append(f)
    seen, todo = set(headers), list(headers)
    while todo:
        for f in into.get(todo.pop(), ()):
            if f not in seen:
                seen.add(f)
                todo.append(f)
    return seen


def sources_of(it, target):
    """The sources of `target` and of the libraries that it links, by paths from the root."""
    seen, todo, found = set(), [target], set()
    while todo:
        name = todo.pop()
        if name.startswith(ALIAS):  # as vtr_target_name in cmake/vtr.cmake
            name = 'vtr_' + name[len(ALIAS):].replace('-', '_')
        if name in seen:
            continue
        seen.add(name)
        found.update(it.sources.get(name, ()), it.library_sources.get(name, ()))
        todo += it.links.get(name, ())
    return {os.path.relpath(f, it.root) for f in found}


def programs(it, test):
    """The targets that a test runs or is said to need."""
    label = 'build-target:'
    return {it.commands[test], *it.wrapped.get(test, ()),
            *(l[len(label):] for l in it.labels.get(test, ()) if l.startswith(label))}


def reached(it, files):
    """The tests of the preset that `it` (cmake_tests.interpret) read, whose programs are built
    from one of `files`."""
    memo = {}

    def hit(target):
        if target not in memo:
            memo[target] = bool(sources_of(it, target) & files)
        return memo[target]
    return [t for t in it.tests if any(map(hit, programs(it, t))) or
            {os.path.relpath(w, it.root) for w in it.words.get(t, ()) if os.path.isabs(w)} & files]


def of(headers, presets, root, tracked):
    """({preset: the tests that one of `headers` reaches}, {preset: why it is not known}).
    `tracked`: the tree's files."""
    files = users(root, tracked, headers)
    found, unknown = {}, {}
    for preset in presets:
        try:
            found[preset] = reached(cmake_tests.interpret(preset, root), files)
        except (cmake_tests.Unsupported, OSError, ValueError, KeyError, IndexError) as e:
            unknown[preset] = str(e)[:160]
    return found, unknown

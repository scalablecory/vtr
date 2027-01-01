"""`footprint.py diff --symbols --by-component`: what the symbols of each component take in two
builds of one program, and the sum of it all.

A symbol belongs to the component whose headers open its namespace, as this tree has them, by the
name of the function or the object itself: its arguments, its template arguments and what it
returns name others. `http`'s server over a `tcp` stream counts for `http`. Components that share a
namespace cannot be told apart and have one line with the names of all. The program's own code has
a line for each outermost namespace or class, and its free functions are among the others.

Tests: tools/tests/test_footprint_by_component.py; mutations:
tools/tests/footprint_mutations.json."""
import re

ITSELF = 'vtr:: itself'  # in no namespace that a component opens
LIBRARY = 'the C++ library'
OTHERS = 'others'  # C's, the compiler's, and what has no namespace or an unnamed one


def owners(registry):
    """{namespace under vtr: the names of the components whose headers open it}. A header set,
    which is no component (cmake/registry.json), has those that nobody else opens."""
    found = {space: {d.name for d in dirs} for space, dirs in registry.owners().items()}
    sets = {}
    for name in registry.header_sets():
        for header in (registry.ROOT / registry.header_set(name)[0]).rglob('*.hpp'):
            for space in re.findall(r'^namespace vtr::(\w+)', header.read_text(), re.M):
                sets.setdefault(space, set()).add(name)
    return {**sets, **found}


def qualified(folded):
    """The qualified name alone of a demangled one whose template arguments are folded away:
    `vtr::a::f<>` of `void vtr::a::f<>(vtr::b::t&)`, and `vtr::a::` of
    `vtr::a::(anonymous namespace)::f()`."""
    name = folded
    while (at := name.find('decltype(')) >= 0:  # what it returns, with parentheses inside
        depth, end = 1, at + len('decltype(')
        while depth and end < len(name):
            depth += {'(': 1, ')': -1}.get(name[end], 0)
            end += 1
        name = name[:at] + name[end:]
    # Before the parameters, and before what stands behind `operator`: `operator bool`.
    return re.split(r'\boperator\b|\(', name)[0].rstrip().split(' ')[-1]


def component_of(folded, owned):
    """What the symbol counts for; `owned` is owners()'."""
    first, *rest = qualified(folded).split('::')
    if first == 'vtr' and rest:
        space = re.match(r'\w*', rest[0]).group()
        names = sorted(owned.get(space, ()))
        return ITSELF if not names else names[0] if len(names) == 1 else 'vtr::%s (%s)' % (
            space, ', '.join(names))
    if first in ('std', '__gnu_cxx', '__cxxabiv1') and rest:
        return LIBRARY
    return first + '::' if rest and re.fullmatch(r'[a-z]\w*', first) else OTHERS


def lines(before, after, owned, fold):
    """The page's lines, of two binaries' [(name, bytes)]: one for each component whose bytes or
    number of symbols changed, the largest change first, and one for all."""
    sums = {}  # bytes and symbols, each before and after
    for side, syms in enumerate((before, after)):
        for name, size in syms:
            its = sums.setdefault(component_of(fold(name), owned), [[0, 0], [0, 0]])
            its[0][side] += size
            its[1][side] += 1
    changed = sorted((it for it in sums.items() if any(b != a for b, a in it[1])),
                     key=lambda it: (-abs(it[1][0][1] - it[1][0][0]), it[0]))
    every = [[sum(its[k][side] for its in sums.values()) for side in (0, 1)] for k in (0, 1)]
    return ['by component: %d of %d differ' % (len(changed), len(sums)),
            *('%+8d %8d -> %-8d %s, %d -> %d symbols' % (a - b, b, a, name, *count)
              for name, ((b, a), count) in [*changed, ('all', every)])]

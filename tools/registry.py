"""The component registry (cmake/registry.json, review C-G4) for the Python tools.

    import registry
    registry.AREAS, registry.HAL_BACKENDS, registry.components('portable')
    registry.namespaces(manifest_entries)  # {component: regex}, derived from its headers

CMake reads the same file (cmake/vtr.cmake, the root CMakeLists.txt), so an area or a
component is added in one place.
"""
import json
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parent.parent
_REG = json.loads((ROOT / 'cmake' / 'registry.json').read_text())

AREAS = tuple(_REG['areas'])
HAL_BACKENDS = tuple(_REG['hal_backends'])
# Where the components are that are no libraries: each a directory with a CMakeLists.txt.
APPLICATION_TOPS = ('platforms', 'examples', 'benchmarks/suite')
SYSTEM_PAGES = dict(_REG['system_pages'])  # library, linux, windows: component names
SHARED = dict(_REG['footprint']['shared'])
UNTRACKED = frozenset(_REG['footprint']['untracked'])


def components(kind):
    """The components of one list: portable, driver, hosted or native."""
    return tuple(_REG['components'][kind])


def header_set(name):
    """(directory, tested_by) of a header set (cmake/registry.json's header_sets: headers
    with no target of their own, such as platforms/web-host), or None when `name` is not
    one. `tested_by` is the component whose tests cover it."""
    entry = _REG.get('header_sets', {}).get(name)
    return (entry['dir'], entry['tested_by']) if entry else None


def header_sets():
    """The names of every header set."""
    return tuple(_REG.get('header_sets', {}))


def freestanding(processor):
    """{'platform': name, 'components': [...]} of a freestanding profile, keyed as in
    cmake/registry.json (VTR_FREESTANDING_PROFILE: x86_64, aarch64, aarch64-kernel, arm,
    riscv32; CMAKE_SYSTEM_PROCESSOR unless the toolchain file sets it)."""
    return _REG['freestanding'][processor]


_NS_RX = re.compile(r'^namespace vtr::(\w+)\b', re.M)
# A namespace block with nothing but declarations of types that are defined elsewhere.
_GAP = r'(?:\s|//[^\n]*\n|/\*.*?\*/)*'
_FORWARD_RX = re.compile(
    r'^namespace vtr::[\w:]+' + _GAP + r'\{' + _GAP +
    r'(?:(?:template\s*<[^{};]*>\s*)?(?:class|struct|union|enum)\b[^{};()]*;' + _GAP + r')+\}',
    re.M | re.S)


def _opened(d):
    """(namespaces under vtr:: the component at d opens outside testing/ directories, those
    its testing/ headers open). One that it opens only to declare a type of another component
    (`namespace vtr::exec { class open_scope; }`) does not count."""
    names, in_testing = set(), set()
    for f in list(d.glob('include/**/*.hpp')) + list(d.glob('src/**/*.cpp')) + \
            list(d.glob('src/**/*.hpp')):
        found = _NS_RX.findall(_FORWARD_RX.sub('', f.read_text(errors='replace')))
        (in_testing if 'testing' in f.relative_to(d).parts else names).update(found)
    return names, in_testing


_OWNERS = None


def owners(root=ROOT):
    """{namespace: {component directory, resolved}} for the namespaces each component of
    the tree (a directory under libraries/, hal/ or one of APPLICATION_TOPS with a
    CMakeLists.txt; its include/ and src/) opens outside its testing/ headers. Computed
    once per process for ROOT."""
    global _OWNERS
    if root == ROOT and _OWNERS is not None:
        return _OWNERS
    root = pathlib.Path(root)
    out = {}
    for top in ('libraries', 'hal') + APPLICATION_TOPS:
        for cm in sorted((root / top).glob('**/CMakeLists.txt')):
            d = cm.parent
            for n in _opened(d)[0]:
                out.setdefault(n, set()).add(d.resolve())
    if root == ROOT:
        _OWNERS = out
    return out


def namespace_of(directory, owned=None):
    """The symbol regex of a component: the namespaces under vtr:: its headers and sources
    open (`namespace vtr::x`), as `vtr::x::` or `vtr::(x|y)::`; None if it opens none.
    A `testing/` header's namespace counts unless another component opens it outside its
    own testing/ headers: simulation's `vtr/net/testing/sim_network.hpp` opens
    `vtr::net::testing`, which is netstack's namespace, not simulation's (`vtr::sim`).
    `owned` is owners()'s map; by default the tree's."""
    names, in_testing = _opened(pathlib.Path(directory))
    owned = owners() if owned is None else owned
    # A namespace this component owns is in `names` already.
    names |= {n for n in in_testing if n not in owned}
    # Implementation-detail namespaces of the root (printf_detail) do not name a component.
    names = sorted(n for n in names if not n.endswith('_detail'))
    if not names:
        return None
    return r'vtr::%s::' % (names[0] if len(names) == 1 else '(%s)' % '|'.join(names))


def namespaces(manifest_entries):
    """{component: regex} for the build manifest's components a consumer gate tracks: every
    one but the shared and untracked ones, from its headers."""
    out = {}
    for c in manifest_entries:
        name = c['name']
        if name in SHARED or name in UNTRACKED:
            continue
        rx = namespace_of(c['dir'])
        if rx:
            out[name] = rx
    return out


if __name__ == '__main__':
    print(json.dumps({'areas': AREAS, 'hal_backends': HAL_BACKENDS,
                      'portable': components('portable')}, indent=1))

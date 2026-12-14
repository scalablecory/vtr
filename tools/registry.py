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
SHARED = dict(_REG['footprint']['shared'])
UNTRACKED = frozenset(_REG['footprint']['untracked'])


def components(kind):
    """The components of one list: portable, driver, hosted or native."""
    return tuple(_REG['components'][kind])


def freestanding(processor):
    """{'platform': name, 'components': [...]} of a freestanding profile, keyed as in
    cmake/registry.json (VTR_FREESTANDING_PROFILE: x86_64, aarch64, aarch64-kernel, arm,
    riscv32; CMAKE_SYSTEM_PROCESSOR unless the toolchain file sets it)."""
    return _REG['freestanding'][processor]


_NS_RX = re.compile(r'^namespace vtr::(\w+)\b', re.M)


def namespace_of(directory):
    """The symbol regex of a component: the namespaces under vtr:: its headers and sources
    open (`namespace vtr::x`), as `vtr::x::` or `vtr::(x|y)::`; None if it opens none.
    A `testing/` header's namespaces count only when the component opens none elsewhere:
    simulation's `vtr/net/testing/sim_network.hpp` opens `vtr::net::testing`, which is
    netstack's namespace, not simulation's (`vtr::sim`)."""
    d = pathlib.Path(directory)
    names, in_testing = set(), set()
    for f in list(d.glob('include/**/*.hpp')) + list(d.glob('src/**/*.cpp')) + \
            list(d.glob('src/**/*.hpp')):
        found = _NS_RX.findall(f.read_text(errors='replace'))
        (in_testing if 'testing' in f.relative_to(d).parts else names).update(found)
    names = names or in_testing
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

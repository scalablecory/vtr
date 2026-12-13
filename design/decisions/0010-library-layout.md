# 0010: Library layout and build helpers

- Status: accepted; the directory amended by [0024](0024-library-sub-areas.md)
  (`libraries/<area>/<name>/`)
- Date: 2026-12-06
- Phase: 0
- Governs: `cmake/vtr.cmake`

## Decision
The layout proposed in libraries/README.md is confirmed:

```text
libraries/<name>/
  README.md  CHANGELOG.md  CMakeLists.txt
  include/vtr/<name>/   src/   tests/   benchmarks/   examples/
```

Every library `CMakeLists.txt` starts with its own `project()` and includes
`cmake/vtr.cmake`, so `cmake -S libraries/<name>` builds it alone. Dependencies are declared
with `vtr_library(NAME x KIND portable DEPS a b)`; a missing dependency target is added from
its sibling directory on demand (`vtr_require`). The helper also records the library in the
manifest used by `tools/check-deps`, installs headers and exports a package config.

Additional libraries not in the original list, created by later records: `core`
(assertions, panic hook, intrusive containers, byte order), `coro` (task type, 0013),
`netstack` (integration of the network protocol cores, 0018), `pci`, `acpi`.

## Consequences
Top-level `CMakeLists.txt` only lists what to build; it never defines library targets.

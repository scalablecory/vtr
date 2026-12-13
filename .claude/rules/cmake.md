---
paths:
  - "**/CMakeLists.txt"
  - "cmake/**"
  - "CMakePresets.json"
---

# CMake

The helpers and the registry are described in `cmake/README.md`; the component layout is
in `CLAUDE.md` ("The map") and the `new-library` skill (step 1).

## Helpers and dependencies

- A component is `vtr_library(NAME <name> KIND ... DEPS ... SOURCES ...)` with
  `vtr_test`, `vtr_fuzz`, `vtr_benchmark` and `vtr_example`, as in
  `libraries/net/http/CMakeLists.txt`. Dependencies are component names (`async-io`),
  never target names.
- A component's `CMakeLists.txt` is a project of its own (`tools/ci.sh standalone`
  builds it alone; `check_release.py` checks it).

## The registry

`cmake/registry.json` is the one list of components that CMake and the tools read
(`tools/registry.py`): the kind lists, the areas, the footprint namespaces. A dependency
rule between components (like `http` not needing the executor) is a line in
`tools/check-deps/rules.json`, not prose. Neither list is repeated in a document: point at
the file.

## Test labels

A script test with known build prerequisites declares `build-target:<target>` labels
(one per target), so `check.py test` builds only those (`tools/README.md`).

## Presets

Pin compilers by absolute path in `CMakePresets.json` (`/usr/bin/g++-14`,
`/usr/bin/clang++-20`): the unversioned names on PATH are llvm-mos.

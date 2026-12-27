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
  never target names. A new DEPS entry also goes into the include lists of the
  component's compile-fail tests (`*_refused`) that list includes by hand. A new
  compile-fail test is registered under `if(VTR_COMPILE_TESTS)` (checked: `ci.sh deps`)
  and takes its flags from a target instead: a response file `file(GENERATE)` writes from
  the target's include directories and definitions, as `hello_web_events_refused` does in
  `examples/hello-web/CMakeLists.txt`.
- An example a usage guide shows is `vtr_example(... OUTPUT examples/x.out)`: its test
  compares what it prints with the file (`...` matches any text); `DRIVER script.py`
  starts the program and compares what the script prints (`cmake/README.md`).
- A component's `CMakeLists.txt` is a project of its own (`tools/ci.sh standalone`
  builds it alone; `check_release.py` checks it).
- Targets using test-only dependencies share their test guard. Check a proportional
  real configuration with tests enabled and disabled: the new test targets disappear
  while ordinary targets remain. A configure-only check needs no tree build.
- A post-link step that reads debug information (`vtr_trace_names`, the images' name
  tables) adds `-g` to its target itself: the standalone build has no build type, so
  nothing else gives it one.
- A function that is asked about a component not defined yet fails; it does not answer no
  (`net-windows`' tests are registered while it is still being defined). A change to who
  gets a check compares the list of its things before and after:
  `tools/build_diff.py PRESET` names the programs that lost or got a source, a library or
  a flag.
- Python: use `${Python3_EXECUTABLE}` or `Python3::Interpreter`, which `cmake/vtr.cmake`
  finds once; never `find_package(Python3)` (checked: `find-python`).

## The registry

`cmake/registry.json` is the one list of components that CMake and the tools read
(`tools/registry.py`): the kind lists, the areas, the footprint namespaces. A dependency
rule between components (like `http` not needing the executor) is a line in
`tools/check-deps/rules.json`, not prose. Neither list is repeated in a document: point at
the file.

## Test labels

A script test with known build prerequisites (including one whose command reads a library
or object file, which the gate cannot build from its path) declares
`build-target:<target>` labels (one per target), so `check.py test` builds only those
(`tools/README.md`); the `vtr_test`, `vtr_benchmark`, `vtr_example` and `vtr_fuzz` helpers
add their own; a test that needs nothing built (a compile-only refusal test) declares
`build-nothing` (checked: `ci.sh deps`). Since labels hold target names, select by whole
label, `ctest -LE '^(long|quiet)$'`, never `-LE long`.

## Presets

Pin compilers by absolute path in `CMakePresets.json` (`/usr/bin/g++-14`,
`/usr/bin/clang++-20`): the unversioned names on PATH are llvm-mos.

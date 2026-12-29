---
name: new-library
description: Checklist for adding a library or driver to vtr (libraries/<area>/<name> or hal/) or finishing one; layout, CMake registration, dependency rules, tests, fuzz target, benchmark, freestanding link, footprint and docs. Use when creating a component or before marking a library's PLAN item done.
---

# Adding or finishing a vtr library

Read `libraries/README.md`, decision 0010 (layout) and the one exemplar of your kind in
`exemplars.md` beside this file; copy its shape, not a neighbour's. A board composition
follows the `add-board` skill instead. Reference files beside this one, each read when
the work is of its kind:
- `conventions.md`: one way to do each recurring job (errors, config and its `valid()`,
  `stats()`, names of fixtures, models, test files and corpora, mutation specs). Read it
  before writing the first public type.
- `readme-template.md`: the README skeleton.
- `checklist-wire.md`, `checklist-numerical.md`, `checklist-audio.md`: the domain
  checklists (step 2).

## 0. Before the code

Walk `plan/rules.md` "Standing quality bar" and "What implemented means" against a
realistic caller: the acceptance criteria, which test establishes each, and which
boundaries are intended rather than missing.

**The second of a family.** Before writing a second implementation of something the tree
already has (a second file system, NIC driver or board, the IPv6 side of an IPv4 path),
list what the first already has (cache, converters, value types, fixture, model), extract
what both need into a shared component or `testing/` header in its own commit, then write
the second against it: copies diverge. If extracting is out of scope, say so in the report
and put a "mirrored in `<path>`: change both" comment on each copied block.

**A finished layer** (one call over several protocols, decision 0261) starts with a page of
five short tables, read by a fresh reader before the first file: strangers (what each may
cause), waits (who ends each), what is shared (files, ports, clocks, and who else uses them
at that moment), references (what outlives what), and events against states, each event also
twice (a cable, a sleep, another network). A repair reads its rows again. Two of the
thing at once, in threads and in processes, belong to the first round that runs. Changes
below the layer are merged before it.

## 1. Layout and registration
- A portable library goes in `libraries/<area>/<name>/`, the area (decisions 0024, 0031,
  0033, 0045, 0051, 0109) being `core`, `io`, `net`, `platform`, `time`, `media`,
  `security`, `storage` or `formats`. Anything that names an OS, device, hypervisor or
  firmware API goes in `hal/` (decision 0025), and so does code needing any non-standard
  header (`<dlfcn.h>`, `<unistd.h>`: portable code may include only `STD_HEADERS` in
  `tools/check-deps/check_deps.py`): `hal/<backend>/<name>/` (`hal/linux/uring`) or
  `hal/<name>/` (`hal/virtio`), kind `hosted`, `driver` or `machine`; check-deps enforces
  both. Each has `CMakeLists.txt`, `README.md`, `include/vtr/<name>/`, `src/` (if
  compiled), `tests/`, `fuzz/`, `benchmarks/`. A private header shared by `src/` files
  goes in `include/vtr/<name>/detail/` (check-deps refuses a quoted include of one in
  `src/`); run `ci.sh deps` after the first commit, not at the end. Smoke-run each fuzz
  target for 10 s before a long run. At depth three the CMakeLists includes
  `${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake` and the CHANGELOG links start
  `../../../` (one level less in `hal/<name>/`).
- `CMakeLists.txt` follows `libraries/net/http/CMakeLists.txt`:
  `vtr_library(NAME <name> KIND portable|driver|hosted|machine|platform|tool [HEADER_ONLY] DEPS ... SOURCES ...)`,
  `vtr_test`, `vtr_fuzz`, `vtr_benchmark`, `vtr_example`; `.claude/rules/cmake.md` has
  the rest. `platform` is a composition root under `platforms/`; `tool` is development
  support, not installed or packaged.
- Add the name to the `portable`, `driver`, `hosted` or `native` list in
  `cmake/registry.json` (`native`: the `KIND machine` components and the platforms).
  Portable and driver components are then linked into the freestanding link probe. A
  component whose headers open no `namespace vtr::x`, or share their contract's, goes in
  the registry's `footprint.untracked` or `footprint.shared`. A new area goes in the
  registry's `areas` and the area lists of `CLAUDE.md`, this skill and
  `libraries/README.md`. A new directory under `libraries/<area>/` needs its name in
  `libraries/README.md`'s area row in the same commit, even before it is a component
  (`docs_check` fails without it); the area README's table row waits for the README it
  links.
- Before naming the component, a public type or a header, run `tools/check.py list
  NAME` and pick another if it is taken.
- A dependency rule from CLAUDE.md (like `http` not needing the executor) goes in
  `tools/check-deps/rules.json`.
- Create the files with Write, not `touch`.

## 2. Code rules
The invariants are in `CLAUDE.md`; the rules for source, public headers, drivers and
protocols are in `.claude/rules/` and load when you open a file of that kind. Read the
header of every API you call first. Walk the domain checklist that applies before the
review does: `checklist-wire.md` (anything with lengths: HTTP, DNS, DHCP, NTP),
`checklist-numerical.md` (`fmath`, `linalg`, `color`, the `time` area),
`checklist-audio.md` (audio and DSP).

## 3. Tests (in the same change as the code)
`.claude/rules/tests.md` says how. For a new library: a test for every behaviour, proved
with `tools/mutate.py` and kept in `tests/mutations.json`; the shared helpers searched
before writing a fake, model, run loop or RNG; the shared contract suite for an I/O
abstraction (`vtr/io/testing/*_contract.hpp`); a fuzz target with seeds for every parser
of network, device or file input; a benchmark for hot paths, with first numbers and the
machine in the README. Errors (decision 0096): a test for each kind and code each public
operation documents, and for the state after it that the README's `### Errors` promises
(strong, basic or broken; the lease back in its pool), each throw path reached through a
`volatile` function pointer (`.claude/rules/errors.md`).

## 4. Gates before the PLAN item is ticked
The gates are necessary, not sufficient. First write down, per mechanism: the peer or
caller behaviours it must survive, with a test each; each resource it acquires or awaits,
with tests for exhaustion, permanent failure and cancellation; arithmetic that can wrap,
tested at the limit; for each matrix row marked `implemented`, the test that fails when
the behaviour breaks (else `partial: <gap>` or `untested`).

Each step below runs once while you develop, beside the code that it is for, with
`tools/compliance/compliance.py check <spec>` for each matrix touched. At the end comes
`tools/check.py done` alone, ten minutes at most (the owner, 2026-12-28); the whole
`tools/check.py gate <name>` is the owner's and a milestone's. `lint --fix` formats the
changed files and names them: Read them again before the next Edit.
```sh
tools/check.py lint --fix                         # clang-format, then clang-tidy, changed files
tools/check.py test <name>_test                  # linux-gcc, debug
tools/check.py test -p linux-clang <name>_test   # optimized: catches HALO and UB-dependent tests
tools/check.py test -p linux-asan <name>_test
tools/check.py build -p kvm-x86_64 vtr_freestanding_probe,freestanding_link_probe   # portable and driver kinds
tools/check.py build -p qemu-aarch64 vtr_freestanding_probe,freestanding_link_probe # the same on AArch64
tools/ci.sh deps
tools/check.py gate <name> --only standalone      # builds the library on its own
tools/check-release/check_release.py build/linux-gcc --only <name>   # what ci.sh release checks
```
A library made of code that exists begins with the move alone, its old user on it and
nothing behaving anew, as the first commit; README, guide and index may still be missing
there, and the commit says so.

Run early, with the first tests:
- `tools/check.py gate <name> --only release` on the skeleton, before the tests. The first
  program built with a new header is its example, and a new public template gets a line in
  a freestanding probe (`tests/freestanding/`) in the same commit;
- `check_release.py --only <name>` and `usage.py status <name>` as soon as the README is
  written: they name what the release step will refuse (every library needs a
  `vtr_benchmark` and a `vtr_example`);
- `tools/check.py gate <name> --only standalone`: it has no build type, so it compiles at
  -O0, where a failure (a function linked only when not inlined) shows nowhere else, and a
  footprint probe that measures code at a call site must hold or set its own `-Og`. Run it
  when a footprint test is written: its pattern names what the fixtures may link;
- the composition's `footprint.py diff --symbols`, at the first build;
- build and lint a kernel or state machine after its first state is written, before the
  function-size limit forces a split of tested code.

A composition that selects the library gets a footprint gate
(`.claude/rules/compositions.md`). Every image, the freestanding link probe included,
links the in-tree runtime (`libraries/core/unwind` and `cxxabi`) with exceptions and RTTI
on; the probe throws and catches through it on each no-OS preset (decision 0096 item 7).
A probe link error (`undefined symbol: memchr`) means the platform runtime lacks a
function: add it to `platforms/uefi-common/src/runtime.cpp`. A fuzz target catches only
the kinds its entry documents (anything else, `std::terminate` or a panic is a crash),
and once the library throws, its README records executions per second before and after
(item 8).

## 5. Docs (same commit)
- `CHANGELOG.md` with an entry for the `project()` version; a new library starts at
  `0.1.0`, experimental (decision 0003).
- `README.md` from `readme-template.md`; its sections are in `.claude/rules/readme.md`.
  It says what the component is now, not how it got there.
- `tools/usage/usage.py index` when the component is new (`ci.sh deps` fails until the
  index in `libraries/USAGE.md` names it); its `USAGE.md` and examples by the
  `usage-guide` skill.
- Standards and compliance matrices: `.claude/rules/protocols.md`. A performance change
  lands with `tools/perf/ab.py diff base change` in the commit message.
- Before the item is ticked: the `adversarial-review` skill in a fresh session; without
  one the library stays `partial: adversarial review not run`, carried into the plan.
- A decision record in `design/decisions/` for any policy or cost with alternatives.
- The checkbox in `plan/phase-NN-*.md`; `libraries/README.md` if the library is new.
  Moving scope between phases or closing a phase with items open is the lead's to decide,
  record and report (`plan/rules.md`, "Go autonomously").

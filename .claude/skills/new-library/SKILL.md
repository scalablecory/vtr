---
name: new-library
description: Checklist for adding a library or driver to vtr (libraries/<area>/<name> or hal/) or finishing one; layout, CMake registration, dependency rules, tests, fuzz target, benchmark, freestanding link, footprint and docs. Use when creating a component or before marking a library's PLAN item done.
---

# Adding or finishing a vtr library

Read `libraries/README.md`, decision 0010 (layout) and the one exemplar of your kind
below. Copy the exemplar's shape, not a neighbour's: an agent generalizes from what it
reads nearby, and the tree holds several variants of most jobs.

| Kind | Exemplar | Copy from it |
|---|---|---|
| Small device driver with a register model | `hal/ti` | header comment with datasheet revision and operation order (`tmp117.hpp`); behaviour-named test cases; the fuzz target over the bus |
| Protocol with timers | `libraries/net/ntp` | the sans-I/O core taking time as an argument (`engine.hpp`) and the coroutine driver around it (`client.hpp`) |
| Header-only template with split bodies | `libraries/net/http` | `server.hpp` holds declarations and contracts, `detail/` the bodies; one corpus directory per fuzz target |
| Compiled library with split sources | `libraries/net/http2` | `src/connection_*.cpp` by concern; `tests/mutations.json` |
| Numerical library | `libraries/time/servo` | accuracy stated as measured; the example (`examples/steer.cpp`) |
| Board composition shared with its twin | `examples/web-app/rpi_app.hpp` with `platforms/rpi-3b` | one `composition` class used by the image and the simulated twin |
| README | `libraries/net/phy/README.md` | the section order; start from `readme-template.md` |

The exemplars do not yet pass every check: each has entries in
`tools/check-release/ratchet.json` (no `Names:` line; headings, test file names or a
config without `valid()`), and `hal/ti`'s model is `tests/models.hpp`. Where one
disagrees with `conventions.md`, the rule files or the release check, those win.

Reference files beside this one, each read when the work is of its kind:
- `conventions.md`: one way to do each recurring job (errors, config, `stats()`, names
  of fixtures, models, test files and corpora, mutation specs). Read it before writing
  the first public type.
- `readme-template.md`: the README skeleton.
- `checklist-wire.md`, `checklist-numerical.md`, `checklist-audio.md`: the domain
  checklists (step 2).

## 0. Caller/API review and acceptance criteria

Production-grade quality is the standing requirement (`plan/rules.md` "Standing
quality bar", owner 2026-12-12), including experimental components. Before runtime
implementation, review a realistic consumer/composition example, ownership,
supported domain, lifecycle/control events, resource/failure behavior and explicit
acceptance criteria. Identify which tests establish each promise and which
measurements need independent references. Separate intentional capability
boundaries from missing verification or mechanisms required for safe use.

Do not quietly reduce the promised domain to the few cases already passing.
Unverified acceptance criteria remain partial work; a test count, benchmark smoke
run, release label or passing gate does not resolve them. Use the owner's scope/
deferral rules for proposed exceptions. A blocked timing run does not block
sample-based artifact measurements or other feasible correctness work.

**The second of a family.** Before writing a second implementation of something the tree
already has (a second file system, a second NIC driver, a second board, the IPv6 side of
an IPv4 path), list what the first already has: its cache, converters, value types,
test fixture and model. Extract what both need into a shared component or a
`testing/` header first, in its own commit, then write the second against it. Copies
diverge: fat's and exfat's copied sector caches already differ in a bounds check
(review 2026-12-13, AW-17). If extracting is out of the item's scope, say
so in the report and put a "mirrored in `<path>`: change both" comment on each copied
block.

## 1. Layout and registration
- A portable library goes in `libraries/<area>/<name>/`, the area (decisions 0024, 0031,
  0033, 0045, 0051) being `core`, `io`, `net`, `platform`, `time`, `media`, `security` or `storage`. Anything that names an OS, device, hypervisor or
  firmware API goes in `hal/` (decision 0025): `hal/<backend>/<name>/` (as
  `hal/linux/uring`) or `hal/<name>/` for a one-component backend (`hal/virtio`), with kind
  `hosted`, `driver` or `machine`; check-deps enforces both, and refuses OS and hardware
  headers or inline assembly in non-test code outside `hal/` and `platforms/`. Each has
  `CMakeLists.txt`, `README.md`, `include/vtr/<name>/`, `src/` (if compiled), `tests/`,
  `fuzz/`, `benchmarks/`. At depth three the CMakeLists includes
  `${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake` and the CHANGELOG links start
  `../../../` (one level less in `hal/<name>/`).
- `CMakeLists.txt` follows `libraries/net/http/CMakeLists.txt`:
  `vtr_library(NAME <name> KIND portable|driver|hosted|machine|platform|tool [HEADER_ONLY] DEPS ... SOURCES ...)`,
  `vtr_test`, `vtr_fuzz`, `vtr_benchmark`, `vtr_example`. Dependencies are component names
  (`async-io`), never target names. `platform` is a board or firmware composition root
  under `platforms/`; `tool` is development support (`tools/testing`, `tools/bench`),
  which is not installed or packaged.
- Add the name to the `portable`, `driver`, `hosted` or `native` list in
  `cmake/registry.json`, the one registry CMake and the tools read (`tools/registry.py`).
  The registry's `native` list holds the `KIND machine` components and the platforms.
  Portable and driver components are then linked into the freestanding link probe
  automatically.
- Before naming the component, a public type or a header, run `tools/check.py list
  NAME`, and pick another name if it is taken: `pool_stats`, `lease`, `secret` and
  `address.hpp` each mean two things today, and every search for them costs a wrong turn.
- If the library has a dependency rule from CLAUDE.md (like `http` not needing the
  executor), add it to `tools/check-deps/rules.json`.
- Its footprint namespace is derived from the `namespace vtr::x` its headers open. One
  that opens none, or shares its contract's, goes in the registry's `footprint.untracked`
  or `footprint.shared`: consumer gates refuse a manifest component that is none of these.
  A new area goes in the registry's `areas`, and in the area lists of `CLAUDE.md`, this
  skill and `libraries/README.md`.
- Create the files with Write, not `touch` (a placeholder made by the shell must be Read
  before Write will replace it). Keep the include directory and namespace the component's
  name unless a decision says otherwise; `tools/check.py list <name>` shows what they are.

## 2. Code rules
The invariants are in `CLAUDE.md`. The rules for source, public headers, drivers and
protocols are in `.claude/rules/` (`code.md`, `headers.md`, `drivers.md`,
`protocols.md`) and load when you open a file of that kind; read the one for your
component's kind before writing it. Read the header of every API you call first. The
recurring choices (errors, config, statistics, names) are in `conventions.md` beside
this file.

Domain checklists, beside this file: walk the one that applies before the review does.
Fresh reviews found each item in work that had passed its own tests (review 2026-12-09).
- `checklist-wire.md`: wire protocols and text framing (HTTP, DNS, DHCP, NTP, anything
  with lengths).
- `checklist-numerical.md`: numerical code (`fmath`, `linalg`, `color`, the `time` area).
- `checklist-audio.md`: audio and DSP.

## 3. Tests (all in the same change as the code)
How tests, fuzz targets and benchmarks are written is `.claude/rules/tests.md` (it loads
when you open a file under `tests/`, `fuzz/` or `benchmarks/`). For a new library:
- unit tests for every behaviour, each proved with `tools/mutate.py`, the mutations
  kept in `tests/mutations.json` so a reviewer reruns them with `--spec`;
- a search of the shared helpers in `tests.md` before writing a fake, a model, a run
  loop or an RNG;
- implementations of an I/O abstraction pass the shared contract suite
  (`vtr/io/testing/*_contract.hpp`);
- a **fuzz target** with seeds for every parser of network, device or file input;
- a **benchmark** for hot paths (parsers, per-packet or per-request code), with its first
  numbers and machine in the README.

## 4. Gates before the PLAN item is ticked
The gates below are necessary, not sufficient. First walk `plan/rules.md` "What
implemented means" for the item, and write down for each mechanism:
- the peer or caller behaviours it must survive (accepts, refuses, reorders, goes silent),
  with the test for each;
- each resource it acquires or awaits and the test for exhaustion, permanent failure and
  cancellation (no retry loop without a suspend, no unbounded device wait, no silent drop);
- arithmetic that can wrap at the type's limit, and the test at that limit;
- for each matrix row you mark `implemented`: the test name, confirmed to fail when the
  behaviour is broken (`tools/mutate.py`). Otherwise mark it `partial: <gap>` or
  `untested`.
Deferrals and deviations are proposed to the owner, not accepted by you.

Then run `tools/check.py gate <name>`, which does all of the following and reports each
step, and `tools/compliance/compliance.py check <spec>` for each matrix the work touches
(no claim without a test that exists). The gate formats changed files first and names
those it reformatted: Read them again before the next Edit. A skipped test fails the
gate. The individual steps, for rerunning one:
```sh
tools/check.py lint --fix                         # clang-format, then clang-tidy, changed files
tools/check.py test <name>_test                  # linux-gcc, debug
tools/check.py test -p linux-clang <name>_test   # optimized: catches HALO and UB-dependent tests
tools/check.py test -p linux-asan <name>_test
tools/check.py build -p kvm-x86_64 freestanding_link_probe   # portable and driver kinds
tools/check.py build -p qemu-aarch64 freestanding_link_probe # the same on AArch64
tools/ci.sh deps
tools/ci.sh standalone                            # builds the library on its own
tools/check-release/check_release.py build/linux-gcc --only <name>   # what ci.sh release checks
```
If a composition selects the library, add or extend a footprint gate
(`tools/footprint/footprint.py check --forbid/--require`, as in
`examples/web-app/CMakeLists.txt`) so compositions that don't select it stay free of it.

## 5. Docs (same commit)
- `CHANGELOG.md` with an entry for the `project()` version; a new library starts at
  `0.1.0`, experimental (decision 0003 has the levels).
- `README.md`: start from `readme-template.md`; the sections and their order are in
  `.claude/rules/readme.md`. It describes what the component is; how it got there goes
  in the commit message and the CHANGELOG, not the README (no review ids, phases or
  dates). Verification is a summary of at most fifteen lines; measured results and
  per-test evidence go in `tests/README.md`.
- Standards and compliance matrices: `.claude/rules/protocols.md`.
- A performance change lands with `tools/perf/ab.py diff base change` in the commit
  message (two runs each when the machine is loaded).
- Before the item is ticked: the `adversarial-review` skill, in a fresh session. A
  library merged or released without one stays `partial: adversarial review not run`, and
  that item is carried into the plan, not left in a merged branch's document.
- A decision record in `design/decisions/` for any policy or cost with alternatives,
  plus a row in its index.
- The checkbox in `plan/phase-NN-*.md`, and the status row and "Last updated" in
  `PLAN.md`; `libraries/README.md` table if the library is new.
- Moving PLAN scope between phases or marking a phase done with items open needs the
  owner's approval: ask, don't decide.

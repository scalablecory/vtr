---
name: new-library
description: Checklist for adding a library or driver to vtr (libraries/<area>/<name> or hal/) or finishing one; layout, CMake registration, dependency rules, tests, fuzz target, benchmark, freestanding link, footprint and docs. Use when creating a component or before marking a library's PLAN item done.
---

# Adding or finishing a vtr library

Read `libraries/README.md`, decision 0010 (layout) and one finished neighbour first:
`libraries/net/dhcp` (header-only, protocol), `libraries/net/http` (compiled sources, fuzz,
interop test), `hal/virtio` (driver with a simulated device).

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
  (`async-io`), never target names.
- Add the name to the `portable`, `driver`, `hosted` or `native` list in
  `cmake/registry.json`, the one registry CMake and the tools read (`tools/registry.py`).
  Portable and driver components are then linked into the freestanding link probe
  automatically.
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

## 2. Code rules that reviews keep catching
- Read the headers of every API you call before calling it (signatures, parameter
  types, ownership). Don't write calls from memory.
- No allocation, exceptions, RTTI or hosted static initialization in portable code.
  Errors are `io::result` / `std::expected`.
- Generic over the I/O concepts (`io::datagram_socket`, `io::byte_stream`,
  `io::timer_service`), not over concrete backends. Protocol cores are sans-I/O.
- Secrets and seeds (ISNs, IDs, probe delays, xids) come from a caller-supplied entropy
  source. A config field for one has no default value, so forgetting it fails to compile.
- Anything that holds a buffer across `co_await` owns it (lease), not borrows it.
- Failures are not timeouts. A retry loop (accept, receive, send, pool acquire) suspends
  on every failure, not only when its timer expires; "returns nullopt on timeout or error"
  followed by a loop is a spin. Device waits are bounded. Drops are counted.
- A timer node is armed and disarmed only by its own executor (decision 0093); arming
  cannot fail. Another core cancels through a cancel source or a posted message.
- Coroutines on a per-request or per-packet path take a frame resource
  (`std::allocator_arg`, `coro/frame.hpp`) from the composition, or the README states the
  frames per operation and where they come from.
- Sequence, window and counter arithmetic is checked at the limit of its type (clamp cwnd,
  wrap sequence numbers through the comparison helpers).
- Comments state what the code does now. When behaviour changes, fix the header comment,
  the README and the matrix row in the same commit.

Domain checklists: walk the one that applies before the review does. Fresh reviews found
these in work that had passed its own tests (review 2026-12-09):
- **Wire protocols and text framing** (HTTP, DNS, DHCP, NTP, anything with lengths): every
  length and count field at 0, 1, its maximum and maximum + 1; duplicated and conflicting
  framing fields (Content-Length with Transfer-Encoding, two Content-Lengths); CR, LF and
  NUL in any value the code writes into a header or a name (response splitting, header
  injection); a value that crosses a buffer boundary; replies from a source that was not
  asked (spoofing, broadcast and multicast sources); a peer whose clock or counter steps
  backwards.
- **Numerical code** (`fmath`, `linalg`, `color`, the `time` area): test against a
  higher-precision reference (`long double`, or mpmath tables in `tests/reference.py`), not
  glibc's double functions; search for the worst arguments (near multiples of pi/2, the
  overflow and underflow thresholds, subnormals, huge arguments, exact halfway cases),
  not only random samples; check special values (NaN, infinities, signed zeros) of every
  function and every branch boundary of piecewise functions (transfer functions, hue
  wrap); state accuracy in ulp as measured, not as hoped. Check that `constexpr` and run
  time give the same answer, and run the accuracy tests with an FMA build too
  (`tools/probe.py --flags="-march=x86-64-v3 -ffp-contract=fast"` shows what contraction
  would change).
- **Audio/DSP:** define and validate artifact budgets over the supported parameter,
  rate, level and state/event domain. Cover control updates, bypass/re-enable,
  structural transitions/reset and stage interactions as applicable. Distinguish
  intended response/control modulation and source quantization from added noise,
  aliasing, DC, ringing, discontinuities and peak growth. Calibrate analyzers and
  validate reference convergence. Preserve worst cases as regressions. A few
  stationary tones do not establish the quality of a general processing surface;
  subjective voicing remains separate from objective numerical/artifact evidence.

## 3. Tests (all in the same change as the code)
- Unit tests with the in-tree harness (`TEST_CASE`, `CHECK_EQ`, `REQUIRE`). One behaviour
  per `TEST_CASE`, named for it, so a matrix row can cite it and a failure says what broke.
- For every exchange with a peer, a test for each thing the peer may do: accept, refuse,
  answer late, answer twice, never answer.
- For every resource: a test with it exhausted (pool of zero, full queue)
  and with the operation failing every time; the test bounds the steps taken, so a spin
  fails instead of hanging.
- Network behaviour: the deterministic simulator. Use `libraries/net/netstack/tests/sim_network.hpp`
  for anything above Ethernet, with loss, reordering and corruption cases and fixed seeds.
- Implementations of an I/O abstraction pass the shared contract suite in
  `vtr/io/testing/*_contract.hpp`.
- **Fuzz target** for every parser of network, device or file input: `fuzz/<x>_fuzz.cpp`
  (see `libraries/net/http/fuzz/parser_fuzz.cpp`) plus a seed corpus in `fuzz/corpus/`. In
  ordinary builds it runs as `<x>_fuzz_replay`; `tools/ci.sh fuzz` runs it for real.
- **Benchmark** for hot paths (parsers, per-packet or per-request code):
  `benchmarks/<name>_bench.cpp` with `BENCHMARK(...)` and `VTR_BENCH_MAIN`
  (see `libraries/core/core/benchmarks/core_bench.cpp`). Record the first numbers and the
  machine in the README. Size the work for measurement; the `<name>_bench_smoke` ctest
  run (`--quick`) must finish well inside its 120 s, so make `--quick` run a fraction of
  the work rather than shrinking the measured size. Take numbers only on a quiet machine
  (check the load first, record it with the numbers).
- **Mutation check** for each behaviour a test claims: `tools/mutate.py FILE --from OLD --to
  NEW TEST [FILTER]` (or `--spec` for several). Each mutation must be `[killed]`; a
  `[SURVIVED]` test does not test the behaviour. Write the mutations down (the commit
  message or the README's "Verification") so the reviewer can rerun them.
- A test that cannot run on this machine calls `SKIP("why")`; never `return` early.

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
- `README.md`: status line (`Status: experimental (0.1.0).`); an opening of two to four
  sentences saying what the library is for and what it is not, then a short feature list
  (one line each, no file paths), not one long sentence; API entry points;
  `## Files`, one line per header and source file saying what lives there (required by
  `check_release.py` once headers plus `src/` exceed three files; a list item each,
  `` - `include/vtr/<name>/x.hpp`: ... ``); ownership/cancellation/allocation,
  "Limits and frames" (every fixed limit, what allocates, coroutine frames per operation,
  measured where a test can check the count), "Known hazards" (`plan/rules.md` item 5;
  "None known" with the reason when there are none), "Not supported" list,
  "Verification" list. Copy the shape of `libraries/net/dhcp/README.md`.
- Standards implemented: a dated row in `research/protocols/standards.md`, deviations
  stated. Compliance matrix rows are written by hand from the code and its tests, one at
  a time, with the status vocabulary of `plan/rules.md`; never generated in bulk. Query a
  matrix with `tools/compliance/compliance.py show <spec> <regex>`, don't print it.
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

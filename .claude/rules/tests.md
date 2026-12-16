---
paths:
  - "**/tests/**"
  - "**/fuzz/**"
  - "**/benchmarks/**"
  - "tools/testing/**"
  - "tools/bench/**"
---

# Tests, fuzz targets and benchmarks

What a test must show for a claim is `plan/rules.md` ("What implemented means", items 2
to 4). This file is how tests are written here.

## The harness

- Tests use the in-tree harness in `tools/testing` (`TEST_CASE`, `CHECK`, `CHECK_EQ`,
  `REQUIRE`, `SKIP`). Enforced by the harness: a binary that runs no case fails, and a
  skip is reported as not passed, never as a pass.
- A test that cannot run on this machine calls `SKIP("why")`; it never returns early.
- A README's Verification gives each test's case count, and the release step checks it:
  a new `TEST_CASE` updates the count, and the line says what the new case covers, in
  the same commit.
- A component's test file is `tests/<component>_<topic>.cpp` (`uring_ipv6_test.cpp`);
  the gate's release step refuses another name.
- Network tests re-exec themselves under `unshare -Urn` through `tools/netns/netns.py`;
  dnsmasq there needs the `nosetgroups` preload shim that helper builds.

## Cases

- Before choosing how a peer behaves in an end-to-end test (what a rival defends, when a
  server answers), list the mutants the test must kill and check that the order of
  events leaves each one visible: a rival defending AAAA renamed the image before its
  lease, and the lease's reissue then hid a rename-without-reissue mutant (2026-12-16).
- One behaviour per `TEST_CASE`, named for it as a sentence, so a matrix row can cite it
  and a failure says what broke. A count in output is asserted as a whole line or word,
  never a substring ("1 item(s)" also matches "11 item(s)"). A check of a displayed
  number bounds its value, not only its form: a status line's NTP offset of
  314,104,570 s passed a form-only regex on two architectures (2026-12-15). No review ids, phases or dates in names (ratcheted:
  the `history` check of `tools/check.py lint`).
- A scenario records what it saw; a `TEST_CASE` checks the observable fields with
  `CHECK_EQ`, so a failure prints the values.
- For every exchange with a peer, a case for each thing the peer may do: accept, refuse,
  answer late, answer twice, never answer.
- For every resource, a case with it exhausted (pool of zero, full queue) and with the
  operation failing every time; the test bounds the steps taken, so a spin fails instead
  of hanging.
- Network behaviour above Ethernet runs in the deterministic simulator
  (`libraries/io/simulation/include/vtr/net/testing/sim_network.hpp`) with loss, reordering and corruption
  cases and fixed seeds.

## Proving a test

Show that a test fails without the behaviour with
`tools/mutate.py FILE --from OLD --to NEW TEST [FILTER]` (or `--spec` for several); it
restores the file whatever happens. A mutant that changes what happens on a repeated event
(a second serving state, a second lease) needs an oracle whose unmutated log shows that
event at least twice; check the log before choosing it (2026-12-16: `hello_web_qemu`
serves once, `m1_uefi` twice). A concept's refusal is tested at run time
(`CHECK(!concept<T>)`), not by `static_assert`: a mutated concept must build and fail, or
the entry counts as invalid, not killed. A mutant that empties an `if` body uses
`(void)0;`, not `;` (`-Werror` rejects an empty body), and never deletes a name's only use
or leaves a local set but unused (GCC rejects that where Clang does not; write
`(void)name;`, or `(void)v6, false` for a condition that was a parameter's only use); a
self-assignment (`x = x;`) fails Clang's `-Wself-assign`. A Python test compares a long
sequence whole (`self.assertTrue(a == b)` or a digest), not with `assertEqual`, whose diff
of a mutant's 40,000-element list looks like a hang (a script's mutant runs at most five
times its oracle's baseline time, at least 20 s, so such a hang shows as `[INVALID]` in
seconds; `--timeout S` or an entry's `timeout` sets the limit instead). To disable a call,
guard it (`if (false) f();` or `&& false`) rather than delete it: deleting a static
function's only call trips the unused-function warning. A mutant of a wait's deadline
keeps the bound finite (`idle_timeout * 720`, not `|| false`): an unbounded pause spins,
and the hang counts as invalid, not killed. Format a file before writing its mutation
entries, or their `from` text goes stale; copy an entry's `from` from the file, never
retype it, and run `--check-spec` after any reflow of a line an entry quotes. Before
writing an entry, trace the path its test's input takes to the mutated line: a test that
an earlier check rejects passes for the wrong reason. Each mutation must be `[killed]`; a
`[SURVIVED]` test does not test the behaviour. Write and run each entry right after the
test it proves (`--match` or `--only new` for the new entries alone, never `--since main`
mid-work: a tool spec whose oracles share one glob selects hundreds), and rerun an entry
as soon as its test, filter or oracle changes, not in a batch at the end: weak tests
surface while their code is fresh (2026-12-16: 28 Linux mDNS entries run as one batch took
56 minutes and showed two weak tests and three unbuildable mutants an hour late). After a
run, rebuild before running a test by hand: `mutate.py` restores the sources but leaves
the last mutant's binary built. Keep the mutations in `tests/mutations.json` (a list of
`file`, `from`, `to`, `test`, `filter`, `why`, and `preset` for one only another compiler
kills, such as Clang's frame elision in `libraries/core/coro/tests/mutations.json`, or
whose test only a cross preset registers, as in `platforms/rpi-3b/tests/mutations.json` (a
cross preset whose test runs under an emulator takes no `filter`: `mutate.py` runs it as a
script test and refuses the filtered baseline);
`libraries/net/http2/tests/mutations.json`) so a reviewer reruns them with
`tools/mutate.py --spec`; the README's Verification names the file, not the list. Where a
composition's spec holds a library's mutations because research reports cite it (the audio
libraries: `examples/contour-wav/*mutations.json`), the library's `tests/README.md` names
that spec instead. Don't break code by editing, running and editing back.

Removing or renaming a test helper, a matcher or a CMake function: grep the component's
`mutations.json` for its name in the same change (a removed raise-forms matcher left a
stale entry).

A spec must still apply after the code moves: a change that moves or rewrites a line an
entry's `from` names updates the entry in the same commit, and reruns it (`--spec F
--since main` runs the entries added since main and those whose file or oracle changed;
`--since main` alone does that over every spec in the tree). A moved directory (an area
rename) moves every entry's paths with `tools/mutate.py --rename-prefix OLD NEW` (a dry
run; `--write`); code split into another file, with `tools/lint/move_entries.py`, and
`--check-spec` names the file a lost `from` went to. Checked: `ci.sh deps` runs
`tools/mutate.py --check-spec` (and `check.py lint` on the specs a change touches),
which fails when an entry's `from` no longer occurs
exactly once, its `test` is not a ctest name of its preset, or its `filter` is in no
`TEST_CASE` name of that test. A mutant on a defensive line no test can reach stays in
the spec with `"expect": "survives"` and its reason in `why`; `--spec` then passes on
it, and fails once something kills it. Before choosing a test to kill a mutant of an
event's order on QEMU (which hook starts NTP), read a baseline run's log for the order
the events come in: DHCPv6 answering before the lease binds settled one in a read, after
a 3-minute baseline-and-mutant run. `--append-to SPEC --why TEXT` writes a single
killed mutation into a spec; `--union SPEC` resolves a merge conflict in one by keeping
both sides' entries.

Every run first compiles each mutant's file alone and reports one that does not build
`[INVALID]` in seconds (`--no-compile` skips that), then runs each oracle on the
unmodified tree and refuses to go on if one fails: a failing oracle would count every
mutant as killed. `--spec F --check --compile` does only the compile pass, no test run;
`--only N` or `--match REGEX` reruns the entries you fixed; `--only new` runs the entries
not yet committed (so run new entries before committing their unit: after the commit it
selects nothing, and its line names `--only branch`, the entries added since the branch
left main) (`--only 3-7` a range); `--test NAME` runs the entries whose oracle is
that test (with no `--spec`, from every tracked spec); and `--indices` prints a selection's indices
without running it. `--quiet` prints
only the lines that are not `[killed]`, and the summary: use it for a run whose output
an agent reads. One run at a time per tree: a second refuses and names the running one's
PID.

A tool's own mutation spec runs its tests under that tool (`tools/mutate.py`'s spec runs
`mutate.py` inside `mutate.py`): keep its environment and its verdict markers out of the
tests' failure messages. Clear in the test any variable the outer run sets (the outer
oracle's `PYTHONDONTWRITEBYTECODE` hid a mutant that stopped the tool from setting it).
The verdict ignores a marker quoted in a unittest failure report, but not one a test
prints outside it.

A test of a `noexcept`, terminate or other can't-happen path calls the throwing code
through a `volatile` function pointer: otherwise the compiler proves the `catch`
unreachable, deletes it, and the test passes for the wrong reason (13j E6). A mutation
that deletes a parameter's only use writes `(void)name;` in its `to`, or `-Werror` makes
it INVALID rather than killed. To disable a condition, write `&& false` (or `& 0` for a
mask) rather than deleting what it reads, which trips unused-variable and
tautological-compare warnings. A `static_assert` guarded by a compile-fail test
(`*_refused`) gets an entry that weakens its condition (`true || ...`): that mutant
still builds everywhere else, and the compile-fail test kills it (`json_fields_refused`,
`hello_web_events_refused`). A mutant that breaks the compile of the passing case reads
as INVALID, so never mutate such a line any other way.

A parser's tests read some inputs as views into longer buffers, or as exact-size heap
copies under ASan: a NUL-terminated literal hides a read past the end (json, 2026-12-15:
three such mutants survived). A suite's one read helper can do the copy for every case
(`read_through` in `libraries/formats/json/tests/json_conformance_test.cpp`: the text
and each decoding buffer `new char[size]`, never a `std::string`, whose NUL and spare
capacity ASan does not flag); a view into a longer buffer goes in a case of its own,
whose next bytes would complete what the view cuts off (`json_reader_test`'s "cut off
by the end of the text").

The Edit and Write tools decode a valid `\uXXXX` you type into the character it names,
even inside a C++ raw string, so a test meant to feed an escape feeds raw UTF-8 and still
passes (json, 2026-12-15: eleven cases). Write such a backslash as `\x5c` (`"\x5cu00e9"`
in a non-raw string), and check a test's input bytes when it is about escapes.

A tool's own tests run the tool on a fixture tree, never on the checkout: a mutant of
the tool can widen what the inner run writes, and a timeout's SIGKILL skips its restore
(a leaked mutant of `tools/mutate/spec.py`, 2026-12-15).

## Shared helpers

An adapter between two concepts is tested over a scripted implementation of its source
concept (`scripted_stream.hpp`, `script_stream.hpp`) before a contract suite runs through
it: a suite over a real implementation hid that `byte_stream_as_stream` assumed one
`await_suspend` form (2026-12-16).

Search this list before writing a fake, a run loop or an RNG:

- Contract suites for every implementation of an abstraction: `vtr/io/testing/`
  (stream, datagram, packet, block, clock, segmentation, socket and stream sources, plus
  `failing.hpp`, `scripted_stream.hpp`, `report.hpp`, and `thrown.hpp`: a caught
  failure's kind as a value to check after the handler), `vtr/allocators/testing/`,
  `vtr/random/testing/`, and `vtr/<bus>/testing/contract.hpp` for gpio, i2c, i2s, pwm and
  spi.
- A contract violation's panic, checked in a forked child: `vtr/testing/panics.hpp`
  (four tests still carry a local `dies()` copy; `plan/upkeep.md`).
- A test reads `.error()` only after `REQUIRE(!x)`: on a result holding a value it reads
  garbage that can equal the expected error (a span pointer's low byte read as
  `out_of_memory`, 2026-12-16).
- Simulated devices: `vtr/pci/testing/sim_config.hpp`, `vtr/rp1/testing/rp1_model.hpp`
  (an RP1 block's model attaches to it), `vtr/sd/testing/sim_card.hpp`,
  `vtr/usb/testing/sim_host.hpp`, `hal/virtio/tests/sim_device.hpp`.
- Seeded random numbers: `random::seeded_source` (`vtr/random/entropy.hpp`).
- A fake or model that a second component needs moves to `include/vtr/<name>/testing/`
  before the second use; a test never includes another component's `tests/` (ratcheted:
  `check_deps.py`, `tools/check-deps/foreign-includes.json`).

## Size and time

A test that asserts an arena peak or a pool's allocation count first lists every
allocation on the path (the router's `arena_handle` in the arena, a coroutine frame, the
block itself), so the check fails when the one it is about moves (`hello_web_memory`'s
`/fail` check passed without its frame until it compared against `/fail/plain`).

A test that takes more than a minute is a defect (`CLAUDE.md`). The minute is the time
ctest reports for it on linux-gcc in `tools/ci.sh build-test linux-gcc` (eight tests at
once) with the machine at the load two build-heavy agents make: a 1-minute load average
up to 16. Other presets run the same test slower, bounded by its timeout times the
preset's `VTR_TEST_TIME_SCALE` (`cmake/vtr.cmake`: 3 under ASan, 20 under an emulator). A
long test under ASan runs at a small size; the full-size scenario runs on linux-gcc and
linux-clang. A test that waits on a real peer (chrony, testssl, tlsfuzzer) is held to
the same minute.

## Fuzz targets

Every parser of network, device or file input has `fuzz/<x>_fuzz.cpp` (see
`libraries/net/http/fuzz/parser_fuzz.cpp`) and a seed corpus in `fuzz/corpus/`, or
`fuzz/<target>_corpus/` for each target when the component has several. Ordinary
builds run it as `<x>_fuzz_replay`; `tools/ci.sh fuzz` runs it for real. A fuzz target's
checking logic (an oracle beyond "does not crash") lives in a `fuzz/` header that a test
of the same component includes and unit-tests (`json_fuzz_check_test`); other
components never include it.

A buffer sized from the input or the state under test is allocated on the heap at
exactly that size, never as a fixed array sized for the largest case: ASan reports only
accesses outside an object, so slack in an oversized buffer hides an overflow. A FAT
checker's bitmap in a 66,600-block global array hid a heap overflow until a unit test
allocated it exactly.

## Benchmarks

`benchmarks/<name>_bench.cpp` with `BENCHMARK(...)` and `VTR_BENCH_MAIN` (see
`libraries/core/core/benchmarks/core_bench.cpp`). The `<name>_bench_smoke` ctest run
(`--quick`) finishes well inside its 120 s: make `--quick` run a fraction of the work
rather than shrink the measured size. Take numbers only on a quiet machine, and record the
load and the machine with them in the README.

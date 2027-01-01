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
  `REQUIRE`, `SKIP`). A binary that runs no case fails, and a skip is never a pass.
- A test that cannot run on this machine calls `SKIP("why")`; it never returns early. A
  case that depends on the build configuration is an `#if` alternative, not a `SKIP`.
- A README's Verification gives each test's case count (checked by the release step): a
  new `TEST_CASE` updates the count, and says what it covers, in the same commit.
- A component's test file is `tests/<component>_<topic>.cpp` (`uring_ipv6_test.cpp`).
- Network tests re-exec themselves under `unshare -Urn` through `tools/netns/netns.py`;
  dnsmasq there needs the `nosetgroups` preload shim that helper builds.
- A script test's temporary directory comes from `run_dir.make(NAME)`
  (`tools/netns/run_dir.py`), not `mkdtemp`: it goes when the process ends, and the next
  run deletes one that a killed run left.
- A page test (`vtr_browser_test`) runs with what a person's browser has, scroll bars
  included. Its layout is checked over a grid of window sizes, and one case lets the
  content grow and compares the places of what must stay. Another turns every control
  through its values at each width and compares the top and height of everything outside
  the control (`contour_looks_test.html`, "turning and choosing moves"): a jump exists only
  between two states, so a check of one state after another misses it. On the page, what
  comes and goes with a control keeps its room (`visibility`).
- Checkouts share compiled files (ccache), so a path in debug information can name another
  worktree: a test that reads one compares only what does not depend on the checkout.
- A stand-in for a system marks what its author assumed and no document says; the first run
  in the real system checks these marks first. A comparison before and after is read as a
  list at its first run, a count is for later ones.
- After a change to a peer's timing in a lab (dnsmasq's ping, a delay, a poll), run the
  lab's test with the most protocols five times: a delay can hide a race in the product.
- Image resource checks use the image's selected features independently of the probes
  a scenario requests. Convert every caller when adding a profile declaration, and
  test feature presence and absence across probe selections.
- Connection-reuse checks pin the transport's identity and disable client automatic
  reconnection. Reusing a client wrapper alone does not prove TCP continuity.
  Retaining a transport across phases also retains its timeout: set each phase's
  I/O budget on the live transport, and test a nearly exhausted preceding budget.

## Cases

- A test of a simulation over time uses items with different start times and checks a
  quantity from a late step: one filled in key order from one start shows no starvation.
- A test of who gets a scarce thing has every side greedy, frees one place at a time, and
  checks each side's part and longest wait.
- A new case is seen to run, not only to pass: look for `skipped` in its first run.
- When a test takes another's place, the old one's mutation entries run on the new one
  before the old one goes.
- A test that fails once with no mutant in it is explained before the next commit, "under
  load" being no explanation; a hang is explained by a dump of its threads. A cause is
  named once the failure comes at will and goes with the repair; until then the message
  says "not explained".
- A test that drives a program through events (a kill, a stop, a restart) counts what it
  asserts from the events, never from two clocks that run side by side: a busy machine
  makes it slower, not wrong.
- A case with a hostile input breaks one rule only; run the mutant of the check it aims
  at when the case is written.
- A case in which a peer's fault costs a resource (a reset or refused stream included)
  repeats the fault more often than there are slots, and checks slots, ids and memory
  after each round; what comes back after a cancellation is checked lease by lease, not
  only by count.
- A predicate over addresses or ranges is tested at the last value inside and the first
  outside, both placed by the test. Code that accepts a range (packet or block sizes) is
  also run at the smallest accepted value, not only the usual ones, and a limit with a
  value that wraps to a good one in the next smaller type.
- A test that injects a fault also checks something only the fault can cause. A test that
  something does not happen has a twin in the same fixture in which it does.
- A call with modes has a table of modes against faults before its cases. A state that
  recovers by itself is checked at every step, not only at the end.
- A test of a sum gives each term a value that changes the answer. A bit-for-bit test of an
  audio chain uses a sound that keeps every limiter and compressor at rest, or says why not.
  A test of what a sound needs lets it come slowly, or says that its first jolt is what
  counts. What a listener can choose while something plays is chosen in the middle of it
  too, not only before it begins.
- A deadline is tested by asking for it, not only by what wakes up. A test that something
  ends early compares its end with the time at which anything else could have ended it.
- A test that uses today's clock names the date on which it stops being valid. Windows'
  `gmtime_s` ends the program after the year 3000.
- What shows that start-up code ran is `volatile` (the compiler may run a constructor
  itself), with a mutant that leaves the start-up call out.
- Code that handles a secret: list each named local that holds or derives from one; each
  gets a stack search (`vtr/testing/own_stack.hpp`) and a mutant of its own. Search after
  the smallest function holding it as well as after the whole operation (later frames
  hide a leak), and run a change to a wipe on `linux-coverage` too, unoptimized.
- For checks that guard an interface, write the table of entry points against checks
  before the mutants: an empty cell is a missing check or a stated reason. A compound
  effect (several words cleared) gets a mutant per part, not one for the whole call.
- A rule with "no", "every" or "all" gets the list of its things before its tests, and a
  case for each: mutants change what is there and do not find what is missing. For counted
  objects that leave a component, each is tested as the last one held.
- A stand-in for a system refuses what that system is documented to refuse, in both ways
  that the real one fails (a value and a throw), for one address and for all. A rule about
  a finished file is tested on the file, not on the options that made it.
- A review's repro becomes a case that is seen to fail on the old code before the fix.
- A template that keeps a caller's T is tested with one whose constructor and move throw.
- A mutation verdict whose oracle was ended by hand (SIGTERM, SIGKILL) is void. An entry
  whose oracle is a limit on cost (steps, bytes, frames) is run again when that cost
  changes, though its own lines did not.
- A mutant that survives is a missing input until you have looked at every caller of the
  function; only then may the code be unneeded. `"expect": "survives"` goes into an entry
  after a run that showed it, never by guess.
- A shared model that needs an OS API lives in `tools/testing`.
- In a fixture on virtual time every wait has a bound, so that adding a periodic timer
  cannot turn a failure into a hang.
- Sequence fixture calls that change counters or protocol state before combining
  their results. For example, store `first = fixture.sealed("first")` and then
  `second = fixture.sealed("second")` before concatenating `first + second`.
  Combining both calls as operands of `+` does not guarantee their evaluation order.
- Subprocess lifecycle oracles retain the parent-acquired process object and check
  terminal state before a test-side poll or wait can perform the missing cleanup.
  They also own independent bounded cleanup for broken mutants. Confirm an adverse
  peer behavior, such as ignoring a signal, was installed before claiming that path. A
  stand-in that waits for a signal blocks it from its start and takes it with `sigwait`:
  a handler with `pause()` can lose it. A test of what is left after an end has a shell
  above the program, as in a person's terminal, and reaches the stage that it ends.
- Callback contexts stay alive until fixture cleanup has drained pending events,
  including timeout and assertion unwind paths. Own them in the fixture or an owner
  whose lifetime includes that cleanup.
- Check terminal readiness and coroutine resumption separately: immediate completion
  need not resume a waiter inline. Account source-free, reader-held and native
  registration-held storage at their respective release boundaries before cleanup.
- One behaviour per `TEST_CASE`, named for it as a sentence, so a matrix row can cite it
  and a failure says what broke. No review ids, phases or dates in names (ratcheted:
  `history`).
- A scenario records what it saw; a `TEST_CASE` checks the observable fields with
  `CHECK_EQ`, so a failure prints the values. A test reads `.error()` only after
  `REQUIRE(!x)`, and an `expected`'s or `optional`'s value only after `REQUIRE(x)`: the
  wrong one reads garbage that can equal what the test expects on one build and not on
  another. In a batch of survey or matrix rows, each mutation entry is written with its
  case: a survivor there is often a missing requirement, not a weak test.
- A count in output is asserted as a whole line or word, never a substring ("1 item(s)"
  also matches "11 item(s)"). A displayed number's check bounds its value, not only its
  form. A test's expected output is written from the formatter's code, not from memory.
  One that holds times is not rewritten before many seeds say whether the change is real.
  A check of a value a real host computes (an offset, a timestamp) runs on that host as
  soon as it is written: a bound taken from the twin does not hold there.
- For every exchange with a peer, a case for each thing the peer may do: accept, refuse,
  answer late, answer twice, never answer. Before choosing how a peer behaves in an
  end-to-end test, list the mutants the test must kill and check that the order of
  events leaves each one visible.
- For every resource but memory (that is a crash: decision 0295), a case with it full and with the
  operation failing every time; the test bounds the steps taken, so a spin fails instead
  of hanging.
- A new deadline, cancellation or refusal is tested with everything on the connection that
  outlives the request in flight (a held response, pipelined input) non-empty.
- A test client that reuses its read buffer clears it after each read (`in.clear()`):
  `read` appends to the lease, and how many reads carry a response is not promised.
- A new ctest label that a stage owns is excluded from every other selection: each
  preset in `tools/ci/run.py` and the gate's standalone step in `tools/gate.py` (grep
  `-LE` under `tools/`).
- A test that replaces `operator new` is not registered under ThreadSanitizer, whose
  runtime defines it (`libraries/io/async-io/CMakeLists.txt`).
- A test with real threads for a rare moment has a twin on one thread in a fixed order.
- A ThreadSanitizer run says something of races when the program has several threads and a
  planted race is reported.
- Network behaviour above Ethernet runs in the deterministic simulator
  (`libraries/io/simulation/include/vtr/net/testing/sim_network.hpp`) with loss,
  reordering and corruption cases and fixed seeds.
- A test that relies on how QEMU models a device under back-pressure (a full FIFO, a
  stopped reader) starts by reading that model in QEMU's source
  (`~/.local/src/qemu-11.1.4/hw/`): QEMU's PL011 blocks the vCPU thread on a stalled
  reader.
- A test of a `noexcept`, terminate or other can't-happen path, or of a throw path, calls
  the code through a `volatile` function pointer: otherwise the compiler proves the
  `catch` unreachable and deletes it.
- A metered or failing heap is declared before every object that frees into it (a
  scenario, a session, a server), so it is destroyed last; run such a test on linux-asan
  at its first build: gcc and clang pass the stack-use-after-scope silently.
- A parser's tests read some inputs as exact-size heap copies (ASan flags a read past
  the end only outside an object; a NUL-terminated literal or a `std::string` hides it):
  one read helper can copy for every case (`read_through` in
  `libraries/formats/json/tests/json_conformance_test.cpp`, `new char[size]`). A view into
  a longer buffer, whose next bytes would complete what the view cuts off, gets a case of
  its own.
- A test whose exact counts depend on Clang's eliding coroutine frames puts that in one
  flag that is false under the sanitizers too (clang's `__has_feature(address_sanitizer)`,
  gcc's `__SANITIZE_ADDRESS__`): they keep frames the optimized image elides (`elides` in
  `examples/hello-web/sim/memory_test.cpp`).
- A hand-made symbol table that names a function by an address range ends the range at
  the next function (for a coroutine, its destroy function after its resume function), not
  at a fixed byte count: instrumentation stretches functions past it (`running_symbols` in
  `libraries/net/web/tests/web_error_test.cpp`).
- The Edit and Write tools decode a valid `\uXXXX` you type into the character, even in
  a C++ raw string: write such a backslash as `\x5c` (`"\x5cu00e9"`), and check the
  input bytes of a test about escapes.
- A case that passes with one compiler and fails with another: look for undefined behaviour
  in the test's own input (a sample beyond full scale converted to 16 bits is one) before
  you touch its bound.
- A test that something moves checks where it is, not only that it never goes back.
- A test that asserts an arena peak or a pool's allocation count first lists every
  allocation on the path (a decoded value, a coroutine frame, the block itself), so the
  check fails when the one it is about moves.
- A test that counts the bytes of `operator new` checks its counter first, in a case of its
  own, and runs on windows-clang: Microsoft's allocator adds 39 bytes to a piece of 4096 or
  more, and its `monotonic_buffer_resource` takes its blocks from there
  (`json_memory_test.cpp`).
- An adapter between two concepts is tested over a scripted implementation of its source
  concept (`vtr/io/testing/scripted_stream.hpp`) before a contract suite runs
  through it: a real implementation hides the forms it does not use.
- A tool's own tests run the tool on a fixture tree, never on the checkout
  (`.claude/rules/tools.md`).

## Proving a test

Show that a test fails without the behaviour with
`tools/mutate.py FILE --from OLD --to NEW TEST [FILTER]` (or `--spec` for several); it
restores the file whatever happens. A change that adds a second guard for a behaviour an
old one already enforces reruns the old guard's entries (grep the specs for it): the old
mutants survive now. Each mutation must be `[killed]`; a `[SURVIVED]` test
does not test the behaviour. Don't break code by editing, running and editing back. A
new fast or short path in a function reroutes its existing tests: rerun that function's
spec entries, whose oracles may no longer reach the mutated line.

**Choosing the oracle.** Trace the path the test's input takes to the mutated line: a
test that an earlier check rejects passes for the wrong reason. To prove one of
several independent assertions, make the others pass in that mutant's fixture.
Random numbers for geometry, times and sums are drawn on a coarse grid (quarters,
eighths) as well as on a fine one: fine ones are hardly ever equal, and what fails is
often two sums that are equal by chance. A condition that compares sums has a case where
they are equal and the answer is still no.
Two programs that find each other are tried over a sweep of the time between their
starts, in both orders and again after an end, before the test takes one value; a case
"at the same moment" checks that the two events did cross, not only how it ended. A test
that fails only at load gets such a sweep on a quiet machine first, and the question
whether a program would be wrong too, before a wait is made longer. A test that waits for
a state also asks once that the change is told when the state was there before it looked.
A recovery oracle isolates its entry point: recovery through wait() can mask a
broken poll() path.
Check a lookup's returned identity against its independently known input before
keeping the result as a later expected snapshot: a consistently wrong lookup can
otherwise agree with its own earlier result.
Lifetime oracles inspect an independent destruction counter before a later operation
can hide premature destruction. A child testing an admission or destruction guard
exits with failure without unwinding after an incorrectly accepted action, so an unrelated
cleanup panic cannot satisfy the oracle.
A mutant of a repeated
event (a second serving state, a second lease) needs an oracle whose unmutated log shows
that event at least twice, and a mutant of an event's order on QEMU needs the order a
baseline run's log shows: read the log before choosing.

**Writing the mutant**, so it builds and its failure counts:
- When several guards enforce the same invariant, a complete restoration of the
  defective behavior can prove the test even when disabling one redundant guard
  survives. Do not invent unrelated behavior to make each guard indispensable.
- Disable a call by guarding it (`if (false) f();`), a condition with `&& false` (`& 0`
  for a mask), an `if` body with `(void)0;`: deleting what they read trips unused or
  tautological-compare warnings, and `;` an empty-body warning, under `-Werror`.
- A mutant that removes a name's only use writes `(void)name;` (or `(void)v6, false` for
  a condition that was a parameter's only use): GCC rejects a local set but unused where
  Clang does not. A self-assignment (`x = x;`) fails Clang's `-Wself-assign`.
- A mutant of a wait's deadline keeps the bound finite (`idle_timeout * 720`, not `||
  false`): a hang counts as invalid, not killed. So does a loop's bound: code a mutant
  could make loop forever answers instead (a stand-in clock moves on at each reading).
- A test loop that takes from a pool until it is empty asserts a bound on what it holds
  (a panic past N leases): under a growing pool, or a mutant that stops refusing, it
  otherwise runs until memory is gone.
- A mutant that leaves a parameter unused fails under `-Werror` (INVALID): mutate the
  use, not the line that is the parameter's only use, or cast it to void in the `to`.
- A mutant that survives on a forwarding line (a wrapper passing an argument on) means the
  test does not go through that wrapper: find the call path and add a case through the
  outermost wrapper; never revert the line.
- A guard with a second guard doing the same job survives alone: mutate both together,
  or name the one oracle that tells them apart.
- A mutation of a `json::fields` entry changes the key string, not the member pointer
  (a renamed member breaks a compile-time check: INVALID).
- A `static_assert` states the invariant's bound (`<=`), not today's value (`==`): an
  equality makes every mutant of the constants it reads fail to compile (INVALID).
- A concept's refusal is tested at run time (`CHECK(!concept<T>)`), not by
  `static_assert`, so a mutated concept builds and fails. A `static_assert` guarded by a
  compile-fail test (`*_refused`) gets an entry that weakens its condition (`true ||
  ...`), which only that test kills (`json_fields_refused`); never mutate such a line
  another way.
- A Python test compares a long sequence whole (`self.assertTrue(a == b)` or a digest),
  not with `assertEqual`, whose diff of a mutant's long list looks like a hang.

**The spec.** Keep the mutations in `tests/mutations.json` (a list of `file`, `from`,
`to`, `test`, `filter`, `why`, and `preset` for one only another compiler or sanitizer
profile kills, as in `libraries/core/coro/tests/mutations.json`, or whose test only a
cross preset registers,
as in `platforms/rpi-3b/tests/mutations.json`; a cross preset's emulator test takes no
`filter`), so a reviewer reruns them with `tools/mutate.py --spec`; the README's
Verification names the file. Where a composition's spec holds a library's mutations
(`examples/contour-wav/*mutations.json`), the library's `tests/README.md` names it.
- Format a file before writing its entries, and copy each `from` from the file, never
  retype it.
- An object over two implementations (two chips behind one socket): try each line of the
  object with the implementation that does not do the same by itself, or its mutant lives.
- Before you explain a survivor, print the input that should reach its line: the test may
  never pass it.
- When two paths have the same effect (an event and a timer), a case for one looks at a
  moment at which the other cannot act yet, and says so.
- A mutant on a defensive line no test can reach stays with `"expect": "survives"` and
  its reason in `why`; `--spec` passes on it and fails once something kills it.
- `--append-to SPEC` writes killed mutations into a spec: one given by `--from`, `--to`
  and `--why`, or a list, `--spec PROPOSED.json`, each entry with its own `why`, over one
  baseline (`--skip-proven` appends what is proven already without a second run).
  `--union SPEC` resolves a merge conflict in one by keeping both sides' entries, but for
  those that one side deleted, which it names.
- `--check-spec` prints `[WARNING]` for a `to` that leaves a name unused and for a `from`
  that moved to another function; it fails nothing. Read the warnings of the specs you
  changed.
- Before a closing selection, verify that each saved entry retains its required
  compiler or sanitizer preset. A successful one-off `-p` run does not establish that
  the stored entry selects the same oracle; check it after appending too.
- A spec must still apply after the code moves. A change that moves or rewrites a line an
  entry quotes rewrites its `from` in the same commit (run `--check-spec` right after any
  rewrite or reflow) and reruns it. An area rename moves the paths with `tools/mutate.py
  --rename-prefix OLD NEW` (dry run; `--write`); code split into another file, with
  `tools/lint/move_entries.py` (`--check-spec` names the file a lost `from` went to).
  Removing or renaming a test helper, matcher or CMake
  function: grep the specs for its name. `ci.sh deps` and `check.py lint` run
  `--check-spec`, which fails on a `from` that does not occur exactly once, a `test` that
  is not a ctest name of its preset, or a `filter` in no `TEST_CASE` name.

**Running.**
- Write and run each entry right after the test it proves (`--only new` for uncommitted
  entries, `--only branch` once committed, or `--match`), and rerun an entry as soon as
  its test, filter or oracle changes, not in a batch at the end. Never `--since main`
  mid-work on a tool spec whose oracles share one glob: it selects them all. A gate without
  `--only` fails at its start while an entry of the branch has no verdict.
- After a code edit, rerun with `--spec F --since main` (the entries added since main and
  those whose verdict the change can affect; it says what it left out and why), one spec
  per background job, smallest first, QEMU-oracle entries last (`--match`). Run
  `--estimate` first. A batch closes with `--since main --skip-proven`, which runs what
  the batch can affect and is not proven at this code; add `--all-inputs` when it changed
  a library that other components' tests are built from. When that selects more than the
  tier holds, a batch closes with `--since origin/main --near-hunks 5`: the entries near
  the changed lines, and those of the branch that never ran. It does not see a change that
  acts through a shared header or test helper: choose those entries by hand.
- **A test meant to cross a threshold asserts that its input crosses it** (a head past
  the headroom, more fields than the inline table, a body past the buffer): a check
  that the size exceeds the threshold, beside the behavior. Inputs that only seem large
  leave the path untaken and its mutants alive. The same for work done in steps: the
  test checks the state in which its input is cut.
- A test that something is absent from a file first shows, on that same file, that what
  would hold it is there, by its structure: a magic number may be the reader's own code.
- A mend that a message names is run by a test, and then the program again. The driver of
  an example that keeps something starts it from two folders.
- A test that takes over calls of the C library first shows, on each compiler, that each
  of them is reached: an optimizing GCC calls `__open_2` for `open`.
- A test of a name, a place or an identity has two candidates, not one, and runs on an
  optimizing Clang preset, which merges what two functions have in common.
- Code generated from a compile-time description (a route table, a schema, a pin list) is
  compared over many descriptions, drawn at random and related to one another: the inputs
  of one description count as one test. A mutant that survives because every fixture has
  one property in common is a finding about all runs over those fixtures. A generator is
  proven with the fault put back, on several seeds, not by a count of its interesting
  inputs.
- Another program's output is compared only for what that program promises: a list without a
  promised order is sorted first. A bad input differs from the good one in something that
  the answer shows, or a wrong answer passes for the right one.
- A stand-in that waits, in a test of a tool, ends before `mutate.py` gives up (20 s) and
  with the program that started it, and an entry names the one test that kills it when
  others in its file wait. A tool's decision is tested first by playing what it asks for
  (the functions between its files), then with one real server.
- A mutant that makes code only slower, or lets it take more memory, survives a test of
  answers: bound the time or count the memory.
- `--quiet` prints what was not killed, the summary and a line a minute: use it for output
  an agent reads. `--estimate` says how long a selection takes; `--indices` prints it
  without running; `--test NAME` selects by oracle; `--only 3-7` a range. `--rerun-failed`
  runs what did not pass in the last run; `--show-output` prints a survivor's output. Exit
  4 is a pass but for entries whose oracle skips on this machine.
- A run that would take over 10 minutes is refused (exit 2) with the command for a part
  that fits, and one that takes longer than it said stops there (exit 3); `--yes` lifts
  both.
- Each run first compiles each mutant's file alone (`[INVALID]` in seconds, and the others
  run; `--no-compile` skips it; `--spec F --check --compile` does only that), then runs
  each oracle on the unmodified tree and leaves out, by name, the entries of one that
  fails there (exit 1). A script mutant runs at most five times its oracle's baseline (at
  least 20 s; `--timeout S` or an entry's `timeout` changes it).
- After a run, rebuild before running a test by hand (`check.py test` does): the last
  mutant's binary is still built, as the run's last lines say.
- One run at a time per tree: a second refuses and names the running one's PID.
- A tool's own spec runs `mutate.py` inside `mutate.py`: clear in the test any variable
  the outer run sets (`PYTHONDONTWRITEBYTECODE`), and print verdict markers only inside a
  unittest failure report.

## Shared helpers

Search this list before writing a fake, a run loop or an RNG:

- Contract suites for every implementation of an abstraction: `vtr/io/testing/`
  (stream, datagram, packet, block, clock, segmentation, socket and stream sources, plus
  `failing.hpp`, `scripted_stream.hpp`, `report.hpp`, and `thrown.hpp`: a caught
  failure's kind as a value to check after the handler), `vtr/allocators/testing/`,
  `vtr/random/testing/`, and `vtr/<bus>/testing/contract.hpp` for gpio, i2c, i2s, pwm and
  spi.
- A contract violation's panic, checked in a forked child: `vtr/testing/panics.hpp`. A new
  test asks for its message with `panics_with`: any panic passes `panics(` (ratcheted:
  `any-panic`). A repro that may crash its binary (a use-after-free) runs in a child too,
  through the same header's `holds_in_child` (the call returns what it saw), so the rest
  of the binary's cases still run until it is fixed. A panic test's path reaches only the
  panic it checks: list the others its path can hit (an intrusive hook's own), or a mutant
  survives masked. On Windows the child runs the whole case again from its start: a check
  that a text is absent stands before any check that prints that text.
- Simulated devices: `vtr/pci/testing/sim_config.hpp`, `vtr/rp1/testing/rp1_model.hpp`
  (an RP1 block's model attaches to it), `vtr/sd/testing/sim_card.hpp`,
  `vtr/usb/testing/sim_host.hpp`, `hal/virtio/tests/sim_device.hpp`.
- A model of a chip or a wire has time: the delay after which an answer is valid, the
  speed at which characters come, pauses, a plug that comes out, a stop and a start. One
  that answers at once hides a read at the wrong edge and every fault that depends on a
  pause. Its rule for what is right uses when a thing happened, not when the code looked.
- An option that protects is tested by the harm: the wrong value is there without it, and
  gone with it. A test that it does what its comment says does not show that it helps.
- Seeded random numbers: `random::seeded_source` (`vtr/random/entropy.hpp`). Never a
  `std::` distribution (`std::normal_distribution`): each standard library gives other
  numbers for the same seed, so make them from the engine's bits. The bound of a
  statistical check comes from a run at least ten times as long as the test's.
- A loop over seeds is a `sim::search` (`vtr/sim/search.hpp`) where the test has a
  simulated world. Before its number is chosen it is run once with as many seeds as fit
  into a minute, at least 300 (a plain `for` loop: `tools/more_seeds.py FILE:LINE`), and
  what breaks there is repaired or named in a comment. The ranges of its dice stand beside
  what the interface accepts (`duration::max()`, a gap longer than the pause): a reader
  finds the ranges that are missing, not more seeds. What the model forgives is a list of
  clauses, each about one event by its own clock, never a time span after a bad one. A
  seed never comes from an address, a clock or a process number: its failure could not be
  run again. Seeds vary the dice, not the world: beside the search stands a list of worlds
  (how many servers, calls at once, what is dead and for how long, servers that disagree).
  A test that plants broken rules to see them found has a line
  `// Breaks rules on purpose` in its source, or `check.py done`, which gives it new
  seeds, always fails.
- A call that waits for something which itself waits (a lookup on a machine that has no
  address yet) has both longest waits written side by side, and one case, without dice, in
  which the inner wait ends just before its own limit.
- A model lists at its top what it leaves out, each with the test that has it. Its inputs
  include what the new code is for: a model of shared questions asks one name twice, and a
  server there is slower than the first wait. A plain older way to the same answer (the
  resolver without sharing) is the best judge: run both on one world and compare. A model
  that permits a loss when it is told also bounds how much ordinary input may be lost,
  else refusing everything passes; and what one sender does all its life (its line end) is
  drawn once for a world, not for each line.
- "Nothing was lost" of such a search counts when it reports how often it was in each cell
  of its table of promises and events, with no cell at 0; events come in pairs, one after
  the other; after a failure the same object goes on in at least half of the runs; the
  world had an earlier life; and it was red on a planted fault of each class, with the
  seed noted beside the number of seeds.
- Code that writes a name or a record over several slots of a medium has a case in which
  it spans two sectors.
- A fake or model that a second component needs moves to `include/vtr/<name>/testing/`
  before the second use; a test never includes another component's `tests/` (ratcheted:
  `check_deps.py`).

## Time

A test that takes more than a minute is a defect (`CLAUDE.md`). The minute is the time
ctest reports for it on linux-gcc in `tools/ci.sh build-test linux-gcc` (one test per
physical core: `ctest_jobs` in `tools/ci/run.py`, four on the 4-core, 8-thread dev
machine, at most eight) with the machine at the load two build-heavy agents make (a
1-minute load average up to 16). Other presets run it slower, bounded by its timeout times
the preset's `VTR_TEST_TIME_SCALE` (`cmake/vtr.cmake`). A long test under ASan runs at a
small size; the full-size scenario runs on linux-gcc and linux-clang. A test that waits on
a real peer (chrony, testssl, tlsfuzzer) is held to the same minute. A test that proves a
deadline runs its program with short timeouts of its own, never the shipped defaults; when
the program takes no such option, the missing option is an open sub-item with the time it
costs.

A new network test that asserts which address family or path wins runs five times before
its first commit: RFC 6724's default policy ranks IPv4 above a ULA, so one pass can hide a
race. A test's listener does not join a multicast group the product must join itself:
Linux's IPv6 multicast-all default then hides a missing join.

On virtual time, a wait with no due event does not advance the clock: a test that needs
time to pass runs a sleeping task (`after()` in `http2_streaming_test.cpp`). A test of "at
once" there compares with `==`, not with a limit.

Before asserting on a counter in an existing scenario, read where it is incremented.

## Fuzz targets

Every parser of network, device or file input has `fuzz/<x>_fuzz.cpp` (see
`libraries/net/http/fuzz/parser_fuzz.cpp`) and a seed corpus in `fuzz/corpus/`, or
`fuzz/<target>_corpus/` for each target when the component has several. Ordinary builds
run it as `<x>_fuzz_replay`; `tools/ci.sh fuzz` runs it for real. A fuzz target's
checking logic (an oracle beyond "does not crash") lives in a `fuzz/` header that a test
of the same component includes and unit-tests (`json_fuzz_check_test`); other components
never include it. A check of an answer gives it room for the longest input, or names the
answer given when it does not fit. A target bounds the work of one input when it is
written, in samples or steps, so that a minute tries thousands. A check with a state of its
own (a last level) says what it still knows after a change that it cannot see.

A buffer sized from the input or the state under test is allocated on the heap at
exactly that size, never as a fixed array sized for the largest case: ASan sees only
accesses outside an object.

## Benchmarks

`benchmarks/<name>_bench.cpp` with `BENCHMARK(...)` and `VTR_BENCH_MAIN` (see
`libraries/core/core/benchmarks/core_bench.cpp`). The `<name>_bench_smoke` ctest run
(`--quick`) finishes well inside its 120 s: make `--quick` run a fraction of the work
rather than shrink the measured size. Numbers are taken by the `measure` skill.

Before asking for a quiet window, read the measured loop's disassembly: two cases that
should differ and measure the same are a sign the compiler folded the work away, and one
below 0.3 ns for each operation counts as empty until its loop has been read.

A library whose speed matters keeps a limit on the instructions of a few cases:
`tools/perf/counts.py write SPEC BINARY NAME...` makes `benchmarks/counts.json`, and
`COUNTS` of its `vtr_benchmark` the test, which needs no quiet machine. A commit that raises
a count says why in its message.

A benchmark of a state machine asserts the state that its name says ("locked", "steady").
A class meant for a microcontroller runs once in an image, with the board's own stack,
before its item is ticked: a hosted test has a stack that hides an overflow.

A tool that compares two things first compares one with itself, over real starts. What its
page promises ("a change of X would show") has a simulated test of how often that is true.

A test that asks again until it works counts how often it had to, and checks the count where
nothing is lost.

A page test reads what a timer draws only after waiting for that drawing (the row it
checks), not for an earlier event of the same update: on a loaded machine the earlier
event comes first.

The repair of a test that fails on a busy machine is shown by making the machine slow on
purpose (a delay in the fake, a longer build): the old test fails with it, the new passes.
First read its message for the order of events: the tool may be wrong, and not the time.

No "..." in an expected output stands over a number that changes from run to run: find
what changes it, and let the peer order its writes. In a test that refuses memory, what
waits is a loop and not a coroutine, whose own frame would be refused too; it runs on
linux-gcc after every edit, since GCC makes the frames that Clang leaves out. Its handler
reads again what it was lent after each call that may fail, under linux-asan: one such line
would have found a use after free that the test ran through.

A test "at every cut" or "at every step" says what its model of the medium forgives (a torn
sector that can be read, a failure that passes), and goes through a table of states, faults
and calls: a sweep over every cut on one kind of medium missed a disk that was stuck for
good and a stranger's table written over.

A check that every wait or every window size of a page test repeats is timed first, with
and without it: 27 ms each were 15 s in one test. A change of a style sheet begins with
pictures of the page, which a script compares afterwards. Room for a finger needs no
larger button: a `::before` over it moves nothing.

A page test that holds its page in a frame: an `IntersectionObserver` without a `root`
ignores its margin there, so what loads "when near" gets `root: document` and a test at
the margin's edge; and one frame shows one page for the whole test (after a second one Tab
stops working). Whether the frame has loaded is noted by its `onload` attribute, never by
a listener that a module sets: on a busy machine the frame is there first, and the test
waits in vain.

A check that an element is in sight also asks whether it is drawn: one that is not has a
box of zeros, which lies inside every window. A check of pixels says its margins in pixels
of the screen, and is tried at scales below 1 and over a sweep of widths.

What installs itself is removed in a test after every setting has been changed, and what is
left is read as names and values. A setting whose meaning or unit changes gets a new place in
the store in the same commit, with a test that the old value is ignored.

A test of what runs over an abstraction names its types (`net::system_network::stream`), not
those of the one implementation there is: it is to run on the next one unchanged.

A test over every value of an enum does not name the last one: the next value breaks it, or
is left out in silence.

A contract suite for a memory provider also runs over one whose chunk is larger than its
page, and on linux-asan at its first build. Code that promises to leave memory for others
is tested over the real page heap, small and full: an allocator that counts bytes has no
runs of one size. A new case of a shared contract is seen to fail once for an adapter that
does nothing, and runs in every test and image that holds the contract. A tool test never depends on an outside
server, nor sends one anything (a child process's environment included).

A new measure of a recording (sound, a capture, a trace) first runs over one whose value is
known, also shifted and with pieces lost, before any run that takes minutes. A script
deletes a recording only when its verdict is good.

A program that names what it sees (a diagnosis, a kind of device or file) has "nothing",
"missing" and "cannot tell" as its first answers, each with a case. Another author then
tries it with kinds that its own author has not listed, the truth written down first; the
report counts known kinds with new numbers apart from new kinds. The numbers it tells are
checked as well as the name, and a repaired kind gets two variants with other numbers.

A benchmark is run once at full length before it is committed, not only with `--quick`: a
server's limit of requests on a connection, or the range of a clock, shows only there.

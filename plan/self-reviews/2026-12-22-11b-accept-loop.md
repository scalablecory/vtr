# Self-review: 11b L2, one accept loop, multishot accept, deferred-close wake

## 1. Header

- Date: 2026-12-22. Task: the 11b L2 batch: multishot accept, one shared accept loop over an
  admission policy, the deferred-close wake.
- Plan items: `plan/phase-11b-io-model.md`, L2: multishot accept, the shared accept loop,
  its admission sub-item, the deferred-close sub-item.
- Branch: worktree-agent-a00fb16e25f3c2991, last commit 4783c185c; merged into main as
  8081ddc79.
- The lead's merge notes: `ci.sh deps` and `hello_web_qemu` on kvm-x86_64 passed after the
  merge. The lead fixed both gate failures I reported, which main had too:
  - `check.py gate` now builds the targets that a selected test's `build-target` labels
    declare. Before the fix, `malloc_shim_programs` under http's gate was "Not Run".
  - rfc9114.md's Scope line no longer names http.

## 2. Process

- **Write the listener contract first.** I started with the footprint-heavy loop and
  multishot code. The contract suite (`listener_contract.hpp`), which the brief's "three
  implementations" line required, came last.
  - Its first version could not kill an order mutant on either stack: no connection was
    ever queued when the first accept ran.
  - Written first, it would have shown that a multishot listener queues only once its
    request is armed, which also shapes `multishot_queue`'s tests.
- **Measure the admission shapes before choosing.** I measured three return shapes
  (prvalue, named result, hybrid) one after another, about 4 minutes of `footprint.py diff`
  each, on two presets. One `probe.py` scratch file with all three shapes, built once on
  clang and gcc and compared with `nm -S`, would have settled it in a single build.
- **Check every program the witness links.** I diffed the footprint before switching the
  Linux host to multishot, then again after. The brief's linux-gcc witnesses link the Linux
  host, so the host switch is growth by design. Listing at the start which code each
  witness links would have saved one six-witness diff, about 25 minutes.
- **Run the release step before the full gate.** `gate --only release,lint` ran only after
  the plan ticks. It found a test file named outside the `<component>_<topic>.cpp` rule
  (`ipv4_test_listener.cpp`) and an old README case count. Running `check_release.py` right
  after adding the netstack test file would have caught both before the plan commit.

## 3. Inefficiency

- **The full gate took 1635 s** (stopwatch around `check.py gate async-io,uring,http,http2,
  web-host,netstack`). Where the time went, from gate.log:
  - Standalone builds: http2 174.8 s, http 151.8 s, netstack 113.2 s, uring 21.4 s. That is
    461 s, plus 99 s of standalone tests.
  - `ci.sh deps` inside the gate: 112 s. I had run it alone two minutes earlier.
  - Per-preset component builds: http on linux-asan 103 s, on linux-clang 63.7 s.
  - tidy: 46 s. Unit tests: under 20 s per component and preset.
  - So about a third was standalone rebuilds. They ran because the netstack and uring
    CMake files changed (a source added to each). http and http2 also rebuilt standalone,
    although their own CMake files did not change.
- **Two mutants were INVALID on first run.** Each removed the only use of a parameter or
  local: `more` in `on_completion`, `wake` in `accept_gate::after`. GCC rejects the unused
  name. The rule is in tests.md; I wrote the mutants from memory instead of rereading it.
- **The contract's first version.** Two mutation runs (uring, netstack) reported
  `[SURVIVED]` before I found the timing cause: the native stack's last ACK and the kernel's
  multishot arming both race the accept. The fix was a fixture `settle()` and an opening
  accept.
- **Context compaction** happened mid-batch. Rereading the transcript summary and the files
  again cost about two tool rounds.
- **Hook refusals.** The shell-edit hook refused an inline Python rename computed into the
  repository. That was one wasted call before I switched to Edit.

## 4. Rework

- **A lease member in the policy.** I tried a policy that held a `vtr::lease`. It made the
  policy non-trivially copyable (+328 bytes) and I reverted to the `admission` struct.
  Cause: I did not check the trivially-copyable requirement against the loop's by-value
  parameter first.
- **The EMFILE test.** It failed first: the accept succeeded with fd 6 == rlim_cur. The
  kernel captures RLIMIT_NOFILE at prep (`accept->nofile`), so the limit must be lowered
  before the submission. Cause: an assumption about when the kernel reads the limit. Reading
  io_uring/net.c's accept prep first would have avoided it.
- **The refused-memory test** failed because the queue already had room from the first
  connection. Cause: the test did not establish its own precondition (no room before the
  refusal).
- **Four uring mutation entries were retargeted** after a lint-forced rename (`s` to `op` in
  `reap`). Cause: the short-name rule (30 lines) was not checked before the edit.
- **clang-tidy use-after-move** in `server_accept.hpp`'s reject spawn. It is a false report:
  that path is never admitted, and the spawns take the stream by reference. The NOLINT that
  covered the old `serve_with` code did not move with it. Cause: moving code without its
  suppressions.
- **hello-web spec #116** went stale when `listen_on` was rewritten. `ci.sh deps` found it.
  Cause: I did not grep the specs for `app.hpp` lines before rewriting the function.
- **http spec #152** (`connection_ended()`) was killed before and survives now: uring's
  listeners wake on `descriptor_freed()`. I reclassified it as an expected survivor and
  recorded a plan gap. This is a real loss of evidence, not a fix.
- **After the merge**, the lead fixed both gate failures. Neither was from this branch, but
  I spent about four minutes proving that on main in a scratch worktree.

## 5. The work product

- **`accept_loop`'s linux-gcc -Og growth** (+384 / +448 bytes for the loop alone).
  - The cause: `admission{taken, reply}` constructs and destroys a `vtr::lease` on the
    admitted path. GCC at -Og keeps the lease's move and reset out of line, so every admitted
    connection pays them.
  - A cheap fix, likely worth doing: split the replying policy into `bool admit(stream,
    stop)` plus `vtr::lease reply()`, which the loop calls only after a refusal. The
    admitted path then names no lease, and the refused path pays what `serve_with` paid.
  - I have not built it, so the size is a prediction. On kvm-x86_64 clang the current
    prvalue form is already −80, so the split must be measured there too: it adds one call
    per refusal.
  - Cost: about 30 lines across http's `serve_policy`, web-host's `plain_policy`, the
    `replying_policy` concept and the loop, plus one footprint diff per preset.
- **The multishot queue's memory** comes from `ring.pages()`: 256 descriptors at first,
  doubling to the limit. The per-listener heap state (`new`) exists so the listener can move
  while its request is in the kernel. That is acceptable; a listener that pinned itself
  would need no heap.
- **The listener contract has two cases.** Missing:
  - close ending a waiting accept, and closing the listener with connections queued. Both
    need a second task in the fixture; uring_multishot_test has them for multishot only.
  - For the native stack, queued connections reset at close is in ipv4_test_tcp.
- **`descriptor_freed` is a `cancel_source` in every ring.** That is +50 bytes in
  `ring::ring` for programs that never wait on it. A ring template parameter, or a
  listener-side token set only by multishot or http, would make it pay-for-use. It is worth
  doing only with the next ring change.

## 6. Scripts and tools

- **The scratch `fp.sh`** (six witnesses, one log each, a sections summary) ran three
  times. Proposal: `footprint.py diff --witnesses FILE` reads `name:preset` lines and prints
  one sections line per witness. That saves writing the wrapper each batch.
- **The scratch `symdiff.py`** (per-symbol `nm -S` deltas of two ELFs, filtered by
  substring) was needed because `footprint.py diff --symbols` keeps only `--top N`, and I
  needed the multishot symbols ranked below the loop's.
  - Proposal: `footprint.py diff --symbols --grep REGEX` over the saved base and new
    binaries, without rebuilding.
  - My script took a substring while I typed a regex, so two calls printed "total +0" and
    misled me for a moment.
- **Gate timing.** No tool prints a gate's slowest steps; I sorted gate.log by hand.
  Proposal: `check.py gate` ends with "slowest: standalone build http2 174.8 s, ...", the
  top five steps.
- **Standalone runs in a batch gate.** The gate ran the standalone step for http and http2
  even though only netstack's and uring's CMake files changed. Worth checking whether the
  rule is "a CMake file it reads changed": http's standalone reads its dependencies'
  CMakeLists. If so, `--standalone-only-changed` would have saved about 400 s.
- **`ci.sh deps` ran twice in a row**: once alone, then inside the gate. A gate flag that
  takes a fresh deps result (same HEAD) would skip the second run.

## 7. Instructions

- **The brief: "Target is no growth" on the linux-gcc hello_minimal and hello_web_events
  witnesses.** Those programs link the Linux host. The brief also implied switching that
  host to multishot ("its only caller", from the plan). Both cannot hold, and the brief did
  not say which wins. I chose the switch and reported the growth.
- **The brief: "the listener queue's contract holds for the native stack and the simulator
  too".** No listener contract existed in `vtr/io/testing/`, so this was a new suite. The
  brief should say "write" rather than imply that one exists.
- **The brief named no witness for the plain uring path without multishot** (a uring
  program that serves no HTTP). The ring's +50 / +86 / +40 bytes show only through
  hello_minimal's symbols.
- **The brief did not cover EMFILE becoming reachable again.** The multishot queue holds
  connections beyond `reserve_descriptors`' sum. It is recorded as a gap, but the descriptor
  budget deserved a line in the brief.
- **vtr-worker.md: "Run the existing source/release preflight at the new path"** concerns
  moved files. A sentence for new test files would have caught the test-file-name rule at
  the first commit: "a new test source: `check_release.py build/linux-gcc --only NAME`".
- **tests.md** says to run each entry right after its test. With entries for a contract
  whose fixtures needed a timing fix, the first runs only proved the fixture weak. The rule
  could add: a contract case meant to establish a queued or buffered state asserts that
  state, as the threshold rule says for sizes.

## 8. What remains

- **The deferred-close loop test** (plan gap under the deferred-close sub-item). A plan:
  - In http_accept_integration_test, configure a short `idle_timeout` and the descriptor
    limit at served connections plus one.
  - Client A connects and sends nothing, so the server's read stays in the kernel.
  - Client B connects; its accept fails EMFILE, and the loop waits.
  - A's idle timeout closes it with the read in flight, so the close is deferred.
  - Check that B is served after the deferred close with `accept_errors == 1`.
  - The mutant `descriptor_wake` → `gate.connection_ends()` should then wake early and hit
    a second EMFILE (`accept_errors == 2`), or wait for the next end.
  - Also needed: a listener without `descriptor_freed()` (a test wrapper over
    `tcp_listener`) to give http's `connection_ended()` call (#152) an oracle again.
  - Cost: about a day's half, mostly making the deferred close deterministic.
    uring_descriptor_test's "descriptor_freed fires" case already does it with a receive
    in flight.
- **The multishot benchmark.** Add a case to `uring_bench`: N connect/accept/close rounds
  over loopback, plain `tcp_listener` against `multishot_listener`, accept awaited in a
  loop. Then run it through the `measure` skill's quiet window and record the numbers in
  the uring README, replacing the old probe's 20%.

## 9. Recommendations

- [code] Split `replying_policy` into `admit` plus `reply()`, so the admitted path names no
  lease; measure on linux-gcc and kvm-x86_64.
- [code] Make `ring`'s `descriptor_freed` source pay-for-use, with the next ring change.
- [script] `footprint.py diff --witnesses FILE` and `--grep REGEX` over saved binaries.
- [script] `check.py gate` prints its five slowest steps, and takes a fresh deps result for
  the same HEAD.
- [rule] tests.md: a contract case that is meant to establish a queued or buffered state
  asserts that state, or has a fixture hook that settles it.
- [agent] vtr-worker.md: run `check_release.py --only NAME` after adding a test source, not
  only after moving one.
- [prompt] Briefs state which wins when a "no growth" witness links code the batch is
  meant to change, and say "write" for a contract suite that does not exist yet.

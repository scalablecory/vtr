# Self-review: M5 dashboard, live-log and HTTP/3 gaps (phases 12g and 11)

## Header

- Date: 2026-12-23.
- Task: the batch "M5 dashboard, live-log and HTTP/3 gaps", seven items:
  1. The runner's http3 case on hello-web's HTTP/3 path.
  2. KeyUpdate 0x010a at every epoch.
  3. HTTP/2 ALTSVC frames.
  4. One unsent buffer per owned write (decision 0117 A1).
  5. Last-Event-ID.
  6. The peer for streamed requests.
  7. HTTP/2 `bad_requests` from a real exchange.
- Plan items: `plan/phase-12g-showcase.md` (A3, the owned-write item, the live-log
  sub-items, the server-answers sub-item) and phase 11 (the runner's http3 case).
- Branch: `worktree-agent-a0862a38ddc455a77`, last commit 5cea7a0c3.
- Merge: 3e9cc9027 on main. The lead reports the intent review said the batch serves;
  there were no merge fixes.

## Process

- **Reading:** I read each item's plan text before starting it. That was enough for items
  1 to 4 and 7. Items 5 and 6 named their call sites in the plan, and following that list
  was right.
- **Item 6, test before wrapper:** I wrote the Alt-Svc wrapper's peer forwarding before
  any test went through it. A mutation survived. I then reverted the forwarding, believing
  it was not on the path. The footprint diff showed that hello_web's HTTPS streams then
  had no peer at all. The right order was a twin case through the wrapper (HTTP/2 on
  TCP 443 in `twin_h3.cpp`) before the forwarding. Mutating the wrapper's line first
  would have shown at once that no test reached it.
- **Item 6, the test found a defect:** the first HTTP/3 log check failed because the
  stream never ended. Tracing it led to `quic::driver::serve`, which skips a closed slot,
  so the idle timeout's closed event was never read. The end-to-end test found it before
  any review did, so the twin-first order paid off there.
- **Merging main:** I merged main only at the batch's end (137 commits behind). The merge
  was cheap (four Markdown conflicts, a spec union, PLAN.md). But the whole-batch gate
  ran after it, so a merge midway would not have saved the gate. It would have let me
  measure footprint against one base: my per-item diffs were against HEAD, and the
  cumulative one against main's tip.

## Inefficiency

- **The combined gate took 8372 s** (2 h 19 min). Two causes:
  - **The quic test list:** 921.6 s on linux-gcc, 646.4 s on linux-clang and 649.4 s on
    linux-asan, about 2200 s in all. On linux-gcc, 40 `quic_runner_<peer>_<case>` tests
    took 921.45 s. The other 15 quic tests took 13.87 s. The slowest were:
    - `quic_runner_ngtcp2_transfer` 55.75 s
    - `quic_runner_ngtcp2_rebind_addr` 48.07 s
    - `quic_runner_ngtcp2_multiplexing` 48.05 s
    - `quic_runner_ngtcp2_chacha20` 47.46 s

    The runner cases run one at a time, because the Docker containers have fixed names.
    They test the `quic_hq` binary of the preset, so they run three times, once per
    gate preset. The asan and clang runs add no evidence about the peers that the gcc run
    lacks. A sanitizer finding in `quic_hq` is better found by `quic_interop` and the
    twins.

    Ways to shrink it:
    - Run the runner label on one gate preset only, linux-gcc (about 1300 s saved per
      quic gate).
    - Have the gate select the runner cases only when quic's or the runner's files
      changed since the merge base. In this batch only item 2 (tls) and the http3 case
      touched them.
    - Within the list: ngtcp2's cases are 40 to 55 s against 15 to 42 s for quic-go's.
      Most of that is container start and the runner's own timeouts, not transfer.
      Splitting further does not help while the cases must run serially.
  - **The standalone builds:**
    - http3 441.2 s
    - web 350.4 s
    - quic 276.1 s
    - http2 256.6 s
    - http 223.7 s
    - netstack 169.1 s

    Each is a fresh tree per component. Gating ten components at once runs six of
    them. They are serial and mostly the same dependencies rebuilt.
- **Mutation script redone:** item 6's script needed a second invocation, because the
  alt_svc mutant was INVALID: a `peer...` pack left unused trips `-Werror`. The
  `((void)peer, ...)` form fixed it.
- **Item 5, invalid and surviving mutants:** removing the overflow guard left `most`
  unused, which made the mutant INVALID. Dropping `c < '0'` or `c > '9'` survived: on a
  4-line feed, `"1x"` still exceeds `next`. A short `resume_from` table of the mutants
  before writing cases would have chosen a 31-line feed and `":"` and `"/"` at once, and
  saved a rewrite of the parser's guard and a second mutation run.
- **Context spent on probing:** a probe `CHECK_EQ` printed the logged lines to find the
  client's address. The client is host index 2, which is 10.0.0.4, not 10.0.0.3. Reading
  `twin_h3.cpp`'s existing expectations (POST lines at 10.0.0.4) would have told me.

## Rework

- **The Alt-Svc wrapper's peer forwarding: written, reverted, restored.**
  - Cause: a wrong assumption that `logged_handler` wraps `announced_handler`.
  - It is the other way round on TCP 443 (`h3_announced_handler` around the logged
    handler).
  - Missing check: the survived mutant should have sent me to find the path, not to
    revert.
- **The quic fix:** I first added a branch for "a datagram closed the connection" too.
  On reading `connection::receive`, a server's connection never goes to `closed` from a
  datagram (a stateless reset drains it), so I removed the branch. That one is cheap
  rework, but it was code written before the reading that showed no path needs it.
- **Item 5's digit check:** rewritten as one unsigned `digit > 9` test after two mutants
  survived. The old form had two comparisons; with the unsigned wrap, the `c < '0'` half
  could not be told apart from the `n >= next` check below it.
- **Lead's fixes after the merge:** none reported.

## The work product

- **`http::detail::call_stream`** mirrors `call_handler`; that is the right shape. The
  open cost is HTTP/1.1's `stream_request` +1055 bytes in `hello_web`, against HTTP/2's
  +220. I recorded it unexamined. A `frames.py list --members` comparison of
  `stream_request` at the merge base and at HEAD would say whether it is the peer
  temporary held across the await or inlined `peer_endpoint()` code. That is worth doing
  before M5 is declared, since every hello_web image pays it.
- **The router's head binding** (`events_argument`) is general and costs a program that
  uses it +136 bytes over the three protocols. One without it is unmeasured, because no
  image has such an events route. A `web_footprint` variant with a head-less events route
  would settle it; it is small.
- **The quic driver fix** belongs in quic's own spec and test, where it is. It is also a
  behaviour change of `driver::serve` that the plan did not name. It is in quic's
  CHANGELOG, and the http3 README says nothing of it. A sentence in http3's README on
  "a silent client's streams end at the idle timeout" would make the guarantee visible
  where users read.
- **`events_twin_test.cpp`** is at about 1,050 lines now. Its live-log cases (about 300
  lines) could move to `sim/events_live_log_test.cpp` as a split, before the next
  live-log change. That is not urgent.

## Scripts and tools

- **Footprint, three runs a turn:** I ran `footprint.py diff --symbols --base REV -p
  PRESET IMAGE` three times per item (hello_web, hello_minimal, then qemu-aarch64), each
  to a file I then read in part.
  - Proposal: `footprint.py diff-set --base REV hello_web:kvm-x86_64
    hello_minimal:kvm-x86_64 hello_web:qemu-aarch64`, building the base once per preset.
  - Output: a line per image with symbols and .text deltas, then the top five changed
    symbols per image.
  - It would have saved two base builds per item, and the hand filtering.
- **Mutation batches:** I wrote four throwaway shell scripts that run `mutate.py ...
  --append-to` in sequence.
  - Proposal: `mutate.py --append-batch FILE.json`, which runs a list of proposed entries
    (file, from, to, test, filter, why) and appends each killed one. It would print one
    line per entry with its verdict and the INVALID compiler message's first line.
  - It would have removed the bash quoting of `$'..\n..'` and the per-mutant log digging.
- **Gate summary:** `check.py gate` printed one line per step. To find what made a step
  slow, I grepped ctest's log for per-test times.
  - Proposal: `check.py gate --slowest N` (or a summary line per test-list step) naming
    its N slowest tests with seconds.
  - It would have answered the quic question without opening `build/logs`.
- **`ci.sh status outer`** lists stages with work left. It cannot say "this branch's
  outer tier would pass" without running outer, which a worker may not do (below).

## Instructions

- **The brief contradicts vtr-worker.md on the outer tier.**
  - The brief: "Before reporting: `tools/ci.sh status outer` passes."
  - vtr-worker.md, "Building on a shared machine": "Never run `tools/ci.sh outer` or
    `last-line`: the lead runs them on main."
  - A clean tree's status shows build and format work left until outer runs. A worker
    can therefore never meet the brief's line without breaking the agent file. I
    followed the agent file and reported it as not met.
  - One of the two should change. Either the brief template says "the lead runs
    `ci.sh outer` on main after the merge", or the agent file allows a worker to run
    outer when its brief asks, alone on the machine.
- **Gate scope on a combined gate:** vtr-worker.md says "In a sweep, gate only the
  components whose library code changed" and that a gate's tests should not be repeated.
  It does not say that a combined `gate a,b,c` runs each component's standalone build
  serially. That is about 29 minutes of this gate, and the sweep rule implies no warning
  about it. A line on that cost would help a worker choose between one combined gate and
  `--only` reruns.
- **"Measure an image that links the changed code":** this held up well. The first
  hello_web diff in item 6 is what showed the Alt-Svc wrapper mattered. The same rule
  should prompt a mutation of a forwarding line before it is reverted; see the
  recommendation tagged skill below.

## Recommendations

- [prompt] Brief template: replace "`tools/ci.sh status outer` passes" with "the lead
  runs `ci.sh outer` on main after the merge" (or state the exception in vtr-worker.md).
- [script] `tools/check.py gate`: run the `quic_runner_*` label on one preset (linux-gcc),
  and only when files under `libraries/net/quic`, `tools/interop` or the qns program
  changed since the merge base. That saves about 1300 s per quic gate, and about 2200 s
  when nothing on the QUIC path changed.
- [script] `footprint.py diff-set`: several images and presets against one base, built
  once.
- [script] `mutate.py --append-batch`: a JSON list of proposed entries, each run and the
  killed ones appended.
- [script] `check.py gate --slowest N`.
- [rule] tests.md, "Proving a test": a mutant that survives on a forwarding or wrapper
  line means find the call path (which wrapper encloses which), not revert the line.
  Write the test through the outermost wrapper.
- [code] Look into `http::connection::stream_request` +1055 bytes for the peer (`frames.py
  list --members` at base and HEAD) before M5 is declared.
- [code] A `web_footprint` variant with an events route whose handler takes no head, to
  measure `events_argument`'s cost for programs that do not use it.
- [code] Split `examples/hello-web/sim/events_twin_test.cpp`'s live-log cases into a file
  of their own.

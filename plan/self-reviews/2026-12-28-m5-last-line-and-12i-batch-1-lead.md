# Self-review: Linux lead, M5's last line, 12i batch 1 and the wrap-up

- **Date:** 2026-12-28. **Session:** the Linux lead's session that closed M5's last line,
  briefed and merged M5b batch 1, and wrapped up on the owner's word ("get it
  tested/reviewed/committed/pushed and then pause").
- **What landed:** the last-line validation for M5 and two fuzz findings it exposed
  (`75ae97b0e`); the M5 coverage record (`98613053f` after a rebase onto the PC's queue);
  12i batch 1 merged (`b0f6fe57c`) with its intent review recorded in the merge commit;
  six lead commits after that (`70485413b` format, `95928a0a2` `request_body.hpp`,
  `9eca8ce12` `read_head`/`no_reader`/frame budgets, `8937bc1a7` showcase and memory
  test, `e653862f3` merge of `origin/main` with the Linux lead's claims answers,
  `488a440a1` the worker's self-review merged with its lessons filed). Worker
  `af06a036451588376` paused with its worktree and branch left in place.
- **Plan items:** M5's last line; M5b (`plan/phase-12i-application-framework.md`) items
  1, 2 and part of 3. Open: owner question 2, the body-rule cost share, B1.4's
  fallbacks/405, B1.5's events captures, and the rest of 12i (B2, A1 to A3).

## 1. Process

- **The last line passed, then the PC's queue landed.** The last-line run at
  `a79d45672` passed every stage (after two fuzz findings, `75ae97b0e`), but the PC's
  queued merges reached `origin/main` before I pushed the coverage record. Rebasing the
  docs commit was cheap; the next last-line runs before M5b closes, as recorded in
  `CLAUDE.md`. Running the last line at a tree that was already behind origin cost a
  statement of which tree passed, not a rerun.
- **The worker's brief was written before the `check.py done` rule existed.** Origin's
  new rule (a finished feature waits 10 minutes at most; `tools/check.py done` is the
  end; `outer` and gates are the owner's and a milestone's) merged while the batch ran.
  The brief asked for `gate` and left `outer` to me; the worker deferred formatting and
  dependent builds, and outer found six post-merge repairs one at a time. Writing the
  brief under the new rule (or re-sending the new end rule when it landed) would have
  moved those six repairs into the worker's ten minutes.
- **For a body-rule and watch change, the checks that tell are the users'.** The brief
  named web, web-json and http, and the three web-server tests the body rule converted.
  It did not name `hello_web_memory` on linux-clang, the `http_frames*` tests, the
  `hello_minimal` footprint gate or web-server's stream-wrapping test. Those are the
  tests that failed. A lead's brief for a changed header or stream contract should name
  the dependent components' whole sets and both compilers (now in the merge-worker
  skill).
- **Intent review paid for itself again.** The anti-monkeys-paw review of batch 1 found
  five things, three real defects: the buffered peer watch ignored a pipelined request,
  the collector used a proposed 401 spelling, and a runtime 401 could go out without
  `WWW-Authenticate` (now answered 500). The worker fixed all three with tests and
  killed mutations before the merge. The other two were the unmeasured footprint (now
  recorded) and a note under the claim.

## 2. Inefficiency

- **Six `ci.sh outer` runs on main** (about 254 s to 1,140 s each; the fixed deps stage
  was 184 to 211 s every time, and `linux-gcc-dependents` 554 to 578 s). Each run
  surfaced one failure: format of two files, the `include/vtr/web/body.hpp` collision,
  `web_server_end_test`'s abort, `hello_minimal_footprint_no_json`'s forbidden symbol,
  `http_frames_awaited`'s missing budget, and (on linux-clang, outside outer)
  `hello_web_memory`'s frame count. Running the tests that touch the changed contracts
  before pushing to outer — or using `check.py done` once it landed — would have cost
  minutes instead of the better part of two hours of machine time.
- **I added a frame budget to one spec and missed the other.** `read_head` got its
  budgets in `libraries/net/http/tests/frames.json`, and the next outer failed
  `http_frames_awaited` because `frames_awaited.json` lacked it too. A grep for the
  coroutine-budget files before rerunning would have caught it in one edit.
- **Diagnosing the 264/1152-byte frame allocations took three instrumented rebuilds of
  `hello_web_memory`** (55 to 67 s each) and an lldb run. The frame sizes matched
  `tools/frames/frames.py list` (264 = `watch_peer`, 1152 = `body_stream::read_of`), and
  the allocation counts came from a temporary `fprintf` in `counted_frames::allocate`.
  One pass with `frames.py list` before instrumenting, or a runtime allocation trace,
  would have saved two rebuilds.
- **Prepared-head sizes were summed with an ad-hoc Python script over `nm -S -C`**
  (856 + 336 + 352 = 1,544 bytes). `tools/footprint/footprint.py probe IMAGE REGEX`
  already sums symbol sizes and would have done it without a heredoc script. The
  showcase's prepared-head paragraph had been stale since 12g (10 statuses, 1,374 bytes;
  actually 11 including 406); nothing checks that paragraph against the image.

## 3. Rework

- **`include/vtr/web/body.hpp` → `include/vtr/web/request_body.hpp` (`95928a0a2`).**
  web-client already
  had `include/vtr/web/body.hpp`; the dependent `web_server_https_test` picked web's
  header and failed to compile. Cause: neither brief nor review checked existing include
  paths in a shared namespace. Rule filed in `.claude/rules/headers.md`.
- **`read_more`'s borrowed lease broke `web-server`'s watched stream (`9eca8ce12`).**
  The batch changed `read_more` to borrow `in.spare()`, so the lease handed to the
  stream held no bytes; web-server marks a request begun only when the lease holds
  bytes, so a pipelined partial head was never begun and the ending stop cancelled it as
  a 408 (`web_server_end_test` aborted on connection reset). Fix: a separate `read_head`
  that moves the lease with its bytes for head reads; body and watch reads keep the
  borrowing `read_more`. Cause: a lease contract changed without running the dependent
  that wraps the stream. Rule filed in `.claude/rules/code.md` and the worker file.
- **`no_body_reader` → `no_reader` (`9eca8ce12`).** GCC `-Og` kept the sentinel's name
  in symbol names of `hello_minimal`, matching the footprint gate's forbidden
  `body_reader`. Cause: a name built from a forbidden feature term; the gate for
  `hello_minimal` was not run when the header changed. Tool request filed as G76;
  agent rule filed for http connection frame tests.
- **`hello_web_memory` on linux-clang (`8937bc1a7`).** The peer watch now frames every
  POST request (`watch_peer` restarted around two body-stream reads and once more for a
  pipelined next request: 5 per request, 4 for a connection's last). The expectation of
  2 was compiler-specific and only linux-clang showed it; outer is linux-gcc. Cause:
  neither worker nor lead ran the linux-clang preset for a frame-layout change. Rule
  filed in `.claude/agents/vtr-worker.md`; the test and showcase were updated, both
  mutation entries rerun and killed.
- **Two ownership or queue merges in one session.** `origin/main` moved twice
  (`51cbf6582` → `726caaf4d` → `e653862f3`): a rebase of a docs commit, then a merge
  with the PC's load tool, `check.py done` and the descriptors work. The merge itself
  was clean; the `docs` check failed on one backticked non-path in my claims reply,
  fixed in the merge commit's amend. The lead's answers to the PC's questions went out
  in that merge: `uring::udp_options::reuse_port` yes; the PC's quic/http3
  connection-scaling branch yes; the hosts' 32 default, `web::h3`'s 4 and netstack's
  `udp_queue` 8 to become configured limits on that branch.

## 4. The work product

- **12i batch 1 is in good shape for a first batch:** the collector specification and
  source exist (unbuilt, kept current with the landed API), decision 0286 is proposed
  and amends the four records, and B1's body rule, valid 401 and peer watch have tests
  and killed mutations. The body rule's footprint cost on a route without a body
  parameter stays an unticked sub-item with the batch's measured diff (its own share is
  to be measured at the introducing commit, noted there).
- **What remains in 12i is the next session's:** B1.4's fallbacks and 405 from the
  table, B1.5's events captures, B2, A1 to A3, the owner's question 2, and the body
  rule's cost reduction.
- **The `read_head`/`read_more` split** duplicates about ten lines between two
  coroutines, and costs one 448-byte GCC frame (`read_head` budgeted in both frame
  specs). It keeps the lease contract of a head read distinct from a body read, which
  is what web-server's wrapper observes; a parameterized version is possible but not
  worth a commit alone.
- **The showcase** was remeasured in full (`hello_web.efi` 1,832,960 bytes, 1,447,073
  code; prepared heads 1,544 bytes over 11 statuses; memory table with 5 connection
  frames for POST and GCC's 4/11) and no longer carries the stale 12g numbers.

## 5. Scripts and tools

- **Prepared-head measurement is manual every time.** A `readme_image.py measure` mode
  that also sums `prepared_head` and `head_pairs` symbols in the image and checks the
  showcase's "Prepared responses" paragraph would have caught the stale paragraph
  before this session and would do this session's manual arithmetic. Input: the same
  kvm-x86_64 ELF; output: status count, the three sums and a `--check` drift line.
- **`frames.py` runtime allocation counts.** `frames.py list` gave the sizes; finding
  which coroutines allocate per request needed instrumenting `counted_frames::allocate`
  in `examples/hello-web/sim/memory_test.cpp`. A `frames.py allocs BINARY TEST` (or a
  count printed by `hello_web_memory --plan`) would show the 264/1152 sizes and counts
  directly.
- **Repeated outer runs:** I ran `tools/ci.sh outer` with a log redirect and tailed it
  each time; `ci.sh status outer` gave no per-stage failure summary beyond the last
  stage's line. The new `check.py done` log (its last lines name what passed and what
  was left out) is the better model.

## 6. Instructions

- **CLAUDE.md's two-tier "Done means gated" changed mid-session** to "Done means tested"
  with `check.py done`. The old text was still in my head when I wrote the brief; merge
  notes to the worker and this session's lead commits should use the new rule from now
  on. I ran outer on main after the merge because the brief and initial process were
  written under the old rule; the last merge used `check.py done` (6 min 48 s) as the
  skill now says.
- **The merge-worker skill's "Remove a worktree" step** conflicts with the owner's
  instruction for this session not to delete worktrees without the owner; I left the
  worktree and branch in place, as instructed. If the owner wants them removed, the
  skill's step is the procedure.
- **The brief's gate line** said "gate web (and web-json, http if you change them)" and
  "once for the batch", which under a 10-minute cap read as "defer everything to the
  lead's outer". The skill now says briefs name what runs before `done`; I filed the
  concrete checks for stream contracts, shared namespaces and http frames.

## 7. Recommendations

1. **tool:** `readme_image.py` measures the prepared heads from the image and checks
   the showcase's paragraph (status count and three sums). [script]
2. **tool:** `frames.py allocs BINARY [TEST]` or a `hello_web_memory --plan` mode lists
   which coroutine frames allocate per request, without a rebuild of an instrumented
   test. [script]
3. **rule:** a lead's brief for a header in a shared include namespace or a changed
   stream/lease contract names the dependents' whole sets and both compilers; already
   filed in the merge-worker skill this session. [skill]
4. **rule:** a new coroutine in a budgeted component means grepping every `*_frames*.json`
   for the component's pattern, not only the spec beside the code. [rule]
5. **code:** the body-rule cost sub-item needs a diff at its introducing commit before
   its share can be closed; recorded in the plan. [code]
6. **prompt/owner:** leave the 12i worker's worktree and branch in place until the
   owner says otherwise (done); the next session resumes 12i from `main` and may reuse
   the worker for batch 2. [agent]

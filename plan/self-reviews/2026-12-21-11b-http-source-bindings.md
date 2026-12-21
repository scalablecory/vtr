# Self-review: HTTP source bindings

## 1. Header

- Date: 2026-12-21
- Task: the HTTP server waits for its request and response buffers when its stream carries
  their sources; `http_hello_exchange` as the Linux root. Two rounds.
- Plan item: `plan/phase-11b-io-model.md`, "Bind sources at composition roots" (one
  sub-item ticked; the parent stays open for the web application, hosts and images).
- Decision: 0122. Costs and tests: [the report](../adhoc/m5-http-source-cost.md).
- Branch: codex/m5-http-source-bindings, tip aa570c6f, merged as 7e6b519a. This branch was
  fast-forwarded to main at 9fdd5fe2 before this was written.
- Lead notes: round 1 (e20badd7) was accepted in design and returned for one defect and
  missing coverage. Round 2 merged without conflicts; the lead updated 11b's status row
  (9fdd5fe2), and `ci.sh deps` passed after the merge (111 s).

## 2. Process

- **The held-response defect should have been a design question, not a review finding.**
  Decision 0122 as first written gave "a response" one deadline and never asked what else
  is on the connection when that deadline ends. `held_` (decision 0052) outlives the request that
  made it, and `send()` joins it to the next response before anything is tested. I knew of
  `held_`: item 7 sends it before a wait, and a case covered that. I treated it as a buffer
  to give back, not as another request's finished answer.
- A small table before the first line of code would have found it: each connection member
  that outlives a request (`held_`, the arena, pipelined input) against each new way the
  next request can end (expired, stopped, refused, handler overran). The held row has the
  lead's case (a) under "overran". Case (b), an overdue response entering `held_`, is the
  same table read the other way.
- Starting round 2 from failing cases worked. They showed a third form nobody had named: a
  held response cut short by what was left of the next one's time, with no overrun at all.
- I ticked "the server waits for its buffers" with the pulling and mixed kinds untested.
  The code they share made me confident; the claim named every kind. The kinds are listed
  in `server.hpp`, so a kind-by-ending list was available from the start.
- Selected-path cost was checked late. In round 2 I measured six ordinary programs after
  the first fix and took their zero as the cost answer. The selected frame came out of a
  command I ran for the report's text sizes.

## 3. Inefficiency

- The first round 2 fix was tested, committed and compared, and its web and http2 runs and
  a mutation run were started before the frame was looked at. All of that was redone. The
  frame listing takes a second and belonged right after the first Clang build.
- `frames.py list` read a stale binary once: my build command named a target that does not
  exist (`http_interop_test`), ninja refused the whole list, and the old
  `http_hello_exchange` printed the old, good numbers. The refusal was on the screen above.
- A probe of the ordinary server took three tries to link (`system_chunks` from
  `allocators-hosted`). `plan/tools.md` already has the item for `probe.py --link`
  resolving dependencies.
- One command waited 120 s on standard input because of a stray `cat > /dev/null`.
- Round 1's gate stopped at the stale "What's left" section, which I was not allowed to
  regenerate, so its steps ran one by one and the complete gate waited for round 2.

## 4. Rework

- **The send coroutine (beda4cd0, replaced in cfdb61ba).** `send_held()` was awaited inside
  `send()`, which has many call sites, so Clang placed a copy in the connection at each:
  8,864 to 13,296 bytes in `http_hello_exchange`. The comment at the top of `send()` says no
  other state for this reason, the lead's message pointed at it, and `.claude/rules/code.md`
  has the rule ("A coroutine awaits each callee coroutine from one call site"). I read all
  three as rules about the ordinary path and about call sites of `send()`, not about a new
  callee below it. The replacement, a flag in padding that `source_state` already had and
  the loop `send()` already had, is also less code. It still costs 552 bytes of frame.
- **Four mutation entries that did not compile (#166 to #169).** They replaced a condition
  with `false` or `true` in a function whose parameters it was the only reader of:
  `-Wunused-parameter`. `.claude/rules/tests.md` says exactly this ("a condition that was a
  parameter's only use"). They ran invalid in a 52-entry run because I validated with
  `--check-spec`, which only matches text. `mutate.py --spec F --only new --check --compile`
  exists for this.
- **A case that proved nothing.** I wrote one for a held response with the only buffer
  before a malformed request; it passed at once, because a malformed request is never one a
  response is held for. Removed. The real path is an arena refusal, now an open sub-item.
- **#152 and #153.** Marked expected survivors in round 1, and killed in round 2 by a case
  with a failed held send. "Nothing a peer can see" was argued from the deadline and the
  stop and forgot the third way a wait ends. The lead's condition on accepting them is what
  made me look.
- Round 1: a root test that included http's example header (refused by check-deps), new
  README hazards missing from the CHANGELOG, two decision records without the new
  directory in Governs.

## 5. The work product

- The capability on the stream was right: two rounds of change left the ordinary server's
  frames and sections alone.
- `source_state` now has four things in it: an idle deadline, a budget, a waiting buffer
  and a flag for the held send. `may_join_held()` is a question that also sets the flag. It
  is small, but its name does not say it writes; I would rename or split it at the next
  change, not now.
- The deeper weakness is `held_` itself. Bytes of finished responses have no deadline and
  no owner of their own, on either server. The open sub-item (a streamed request that
  aborts drops the held response) is the same shape of defect in ordinary code, and the
  comment in `finish()` that says it cannot happen is wrong. One rule, "held bytes leave
  before the next request can fail", would fix both, at a cost in batching to be measured.
- The new cases run over simulated and scripted streams with fixed pools. That suits
  deadlines, but no pulling or mixed handler has waited on the native stack or io_uring.

**For the web application and image unit, in this order:**

1. The selected connection's largest Clang frame, before any other work, for the handler
   kind the web application uses. `http_hello_exchange` is at 9,416 bytes with a buffered
   handler; the web application's handler and streams add to it, and the frame class ends
   at 16,384. The ordinary server once passed it (16,552, phase 13h).
2. `server.hpp` is at 998 lines of 1,000. Split it first, as a move, before adding a line.
3. `write_timeout` covers a pulled body with sources. Check the web application's upload
   route against its configured `write_timeout` and `body_timeout` before turning them on.
4. The images' over-capacity and error paths still try once. Their pools' sizes decide how
   often that is seen, and the counters differ: a wait that ran out is in `timeouts`,
   not `no_buffer`, so a `/stats` reader or test that watches `no_buffer` sees nothing.

## 6. Scripts and tools

- `cmp.sh` (scratch, 25 lines): allocated sections, sized symbols and symbol names of named
  binaries in two trees, one line per result. Run four times in round 2 and always followed
  by a loop over `frames.py diff`. `plan/tools.md` already plans this comparison in
  `footprint.py diff`: one line per program, details only on a difference. It should treat
  GCC's numbered local constants (`C.2507.0`) as equal, which cost a look by hand, and
  refuse a binary older than its sources, which would have caught the stale one.
- `mutate.py --check-spec` says "0 problem(s)" for entries that cannot compile. That is
  documented, but the line could name the command that does compile them.

## 7. Instructions

- `.claude/rules/code.md`: "Funnel the cases into one await". Clear about many awaits in
  one function, silent about one new await inside a function that itself has many call
  sites, which is what happened. The cost multiplies through the callers.
- `.claude/agents/vtr-worker.md` asks to measure "a program that does not opt in" and "one
  that does", with `footprint.py`. Neither it nor the brief asks for the opted-in frame,
  and `http`'s frame budgets cover `http_test` and `http_awaited_test` only, so a full gate
  passed with 13,296 or 9,416 alike.
- The agent file's rules on failure paths ask about the defects in "every library the case
  crosses", not about other requests' state on the same connection.
- The brief and the agent file ("Don't edit `PLAN.md`") forbid what `.claude/rules/plan.md`
  asks ("Run `tools/plan.py write` as the last step before any commit touching a phase
  file") and the gate checks. Round 2's authorization resolved it for this branch only.

## 8. Recommendations

Each was searched for in `.claude/`, `plan/rules.md`, `plan/tools.md` and the phase files
and not found there.

- **code:** a frame budget for the waiting connection (a `frames_sources.json` in http's
  tests, over `http_sources_test`), as the ordinary and awaited ones have, before the web
  application selects sources.
- **rule (`tests.md`, Cases):** a new deadline, cancellation or refusal is tested with
  every member that outlives the request in flight (held responses, pipelined input)
  non-empty.
- **rule (`code.md`):** extend the one-call-site rule: a new await inside a coroutine
  counts once for each call site of that coroutine; list the largest Clang frame of a
  program that selects the feature at its first build.
- **script:** add to the planned `footprint.py diff` extension (`plan/tools.md`, "From the
  counted-parts self-review"), not a new command: the `frames.py diff` line per program,
  GCC's numbered local constants folded, and a refusal of a binary older than its sources.
- **agent (`vtr-worker.md`):** its "Don't edit `PLAN.md`" should except the section that
  `tools/plan.py write` generates, which `.claude/rules/plan.md` tells every phase-file
  commit to regenerate and the gate checks.

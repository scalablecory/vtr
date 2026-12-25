# Self-review: 12m batch 3, data in and out

- Date: 2026-12-25. Task: the calls that the guides of `json`, `uri`, `field-coding` and
  `web-json` asked for (decision 0255). Plan items: those four in
  `plan/phase-12m-apis-from-examples.md`. `field-coding` is ticked, the others stay open.
- Branch `worktree-agent-ad8694903d959fa6b`, reported at `113f18487`, merged as
  `cdbd1fc23`.
- The lead's merge notes: no conflicts. The lead's fixes: a blank line at the end of
  `field-coding`'s USAGE.md, 0255's Status to auto-accepted, the claim narrowed, the notes
  to the Linux lead. `merge.py check` passed.

Times are from the session's transcript, 05:47 to 08:08. Waits of more than 75 seconds,
the approval of the record included, were about an hour of the 2 hours 21 minutes.

## Process

- The four fresh readers came after the guides, READMEs, mutation entries and the commit
  that I took for the last. They found four faults in code (a default value that throws
  ended the program, `each` took a dying string, `explain` hid the wrong part of an
  address, a `check()` of another form was ignored) and missing calls
  (`read_integer`, `with_query` from a span). A reader with the header and the examples
  alone, before the guide, would have found the same, and the guides would have been
  written once.
- I ran `footprint.py diff` of `hello_web` after the code was finished. It showed +624
  bytes on a program that uses nothing new: one function wrote the 400, the 422 and the
  503. The worker file asks for that diff right after the first edit of a shared unit. The
  split into `json_problem.hpp` and `checked.cpp` then moved code that mutation entries
  quoted, so they were repaired too.
- Writing the record with target programs that do not compile yet, and having it approved
  first, was right: no call was renamed for the design afterwards.

## Inefficiency

- **The end was mostly waiting.** From the merge of main at 07:34 to the last result at
  08:08 were 34 minutes, about 29 of them in waits. In order: mutations, four fuzz targets
  and ASan tests in one job (12 min 11 s), a hanging command (2 min), the fuzz fix
  (1.5 min), a gate that failed at deps (1 min 42 s), `ci.sh deps` (2 min 11 s), the gate
  (5 min), the dependents and the QEMU boot (4 min).
- The 12-minute job was one serial chain, and its result came at its end. The fuzz failure
  was in it, behind all mutations. Fuzzing first, in a job of its own, would have shown it
  about ten minutes earlier.
- During these waits I had nothing left to do, as the documents were finished before. The
  documents and the plan edits (07:22 to 07:34) should have been written while the
  mutations ran: Markdown is free then.
- The first gate stopped at deps after 93 seconds for one stale generated page.
  `tools/boards.py check` alone takes 10 seconds. `commit_checks.py` had passed on the
  commit that made the page stale.
- The dependents ran after the gate only because I had not planned them. `hello_web_linux`
  and `hello_web_qemu` end as `[FAIL] ... SKIPPED` here, as curl has no HTTP/3, and I
  read three logs to see that it was the known skip.

## Rework

- `rewrap.py --fix` on the 12m phase file reflowed some 200 paragraphs of other people's
  items (1,760 changed lines). I restored the file and made my edits a second time. Cause:
  I used the call that is right for a component's own README. The form with a line number
  exists, and is what `.claude/rules/plan.md` names.
- The fuzz target failed on a member name of 2 KB. The library did what is documented; the
  target's check forgot that a problem may not fit its 2 KB response. The check was that
  way on main. The first 60 seconds of fuzzing (1.8 million runs) had not found it.
- One mutation entry went stale twice: `clang-format` broke the quoted line differently
  after each edit. I gave the condition a name (`names_check`) so that it fits on a line.
  I should format before I copy the line.
- Two slips of mine: a command with a stray `cat > /dev/null` hung for its 120 seconds,
  and a placeholder went into json's guide for a minute.
- **After the merge `json_memory_test` failed on windows-clang, 4 of 8 cases, and held up
  the push.** I had never built the batch there, although the worker file asks for it at
  a component's first build. One run at that time takes about half a minute. The library
  was right and the test's counting was not: its store took its memory from the
  `operator new` that the test counts, and Microsoft's `std::allocator` adds 39 bytes to
  a piece of 4096 bytes or more. On Linux the first was hidden, as libstdc++ asks an
  aligned `operator new` that the test does not replace. While I looked I found that the
  bytes that a refused text takes from the store were counted nowhere, so one check could
  not fail. A program that counts allocations needs a case for its own counter first; it
  has one now.
- The lead's fix: the blank line at the end of the guide. I had printed that very tail
  while grading, and no check of ours looks for it.

## The work product

- `asks_inside` in `vtr/web/json.hpp` walks a body's types to refuse a nested `check()`
  that nobody asks. The same walk could ask them, with the pointer prefixed, which is what
  the reader wanted. Worth doing with `web-json`'s next item, and the refusal then goes.
- A body that has its own `check()` and forgets a member's is still silent. It is in
  Known hazards. The item above ends it.
- `web::testing::ask` belongs in `web`. It is in `web-json` because `web` was not mine to
  change. That is question 3 of the record.
- 16 bytes of constants are left on a program that uses nothing new. I reported them and
  did not look for their cause.
- The mutations that I reran are this branch's (84 entries). The other 199 were selected
  by `--since` only because a CMake file had changed, and I left them out.

## Scripts and tools

- `mutate.py --since` selects every entry of a spec when the component's `CMakeLists.txt`
  gains a test or a source. All 283 were chosen so, 114 of them as "build". Wanted: a
  change that only adds a target selects nothing of the old targets.
- `rewrap.py --fix FILE` could refuse a file under `plan/` without a line, or take
  `--changed` and touch only paragraphs that differ from HEAD. That would have saved
  writing the plan edits twice.
- `check.py test` could report a known skip as its own state, with the reason in the
  line: `[SKIP] hello_web_qemu: curl with HTTP/3 is not built`.
- The waits above came from a script that I wrote by hand over the transcript.
  `tools/sessions/stats.py` takes no single file. Wanted: `stats.py --waits FILE`, a line
  for each wait of over a minute with the command that it was for.

## Instructions

- "Fuzzing: 60 s" and "gates, mutations, footprints and repeats run once, at the end" do
  not say in what order. I ran the longest first and the one most likely to find a fault
  behind it.
- "Independent parts run at the same time" and the brief's "2 jobs" pull against each
  other: with two jobs I chained everything. The brief could say what may overlap, for
  example one fuzz target beside a mutation run once its binary is built.
- `vtr-worker.md` names `ci.sh deps` before the gate, but not what a changed component
  makes stale outside itself: the Hyper-V page, the image sizes in two READMEs.
- The brief asked for the fresh readers "after each API is there". I read that as after
  each guide. "Before the guide is polished and before mutation entries" would have said
  it.

## Recommendations

- **script:** `commit_checks.py` runs `tools/boards.py check` when a component changed,
  and `git diff --check` on what is staged (the blank line, the stale page).
- **script:** `rewrap.py --changed`, and a refusal of `--fix` on a whole file in `plan/`.
- **script:** `mutate.py --since`: a CMake change that only adds a target selects no old
  entry.
- **agent:** the order at the end: `ci.sh deps`, fuzzing, footprint, then the mutations,
  the gate last. What finds faults quickest goes first, and each job reports on its own.
- **agent:** keep document work for the waits; do not finish it before the long runs
  start.
- **prompt:** fresh readers get the header and the examples before the guide is written
  out.
- **rule:** (`tests.md`) a test that counts what it is asked for first tests its counter:
  a known request on each standard library, and that its own fixtures are not counted.
- **script:** `check.py gate` says when a component of the gate is built on
  windows-clang and has not run there at this code.
- **rule:** (`tests.md`) a fuzz check of an answer sizes its buffer from the input, or
  names the answer given when it does not fit.
- **code:** ask members' `check()` with the pointer prefixed (12m, `web-json`).

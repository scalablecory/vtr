# Self-review: 12g (a), the web-json review's findings WJR-1 to WJR-6

- Date: 2026-12-15
- Task: fix WJR-1 to WJR-6 (`plan/reviews/2026-12-15-web-json.md`), filed under 12g (a)
  in `plan/phase-12g-showcase.md`
- Branch: `worktree-agent-a14e242ef259b1015`; merge commit 8d1084a5
- Lead's merge notes: merged without conflicts; plan, docs_check, decisions, indexes,
  readme sources and deps passed after it. The HTTP/2 streaming branch landed mid-task:
  the lead asked me to merge it before the web-json work (`body_reader` became
  `body_parameter`), which merged cleanly except for one CHANGELOG hunk.

## Process

The order mostly worked: apply the review's patch, fix json (WJR-1, 2), take the
footprint diff at the first build, write the spec entries, then web-json. Two things I
would do differently:

- Build linux-gcc at the first build of a header template, not only linux-clang. A fold
  with a counter (`std::size_t i` incremented inside a lambda over the pack) is "set but
  not used" for GCC when the pack is empty, which `fields()` now makes possible. Only the
  gate found it, after about 10 minutes of gate time, and the fix rewrote the code two
  spec entries quoted. The worker brief says "build linux-clang as well as linux-gcc".
  I read that as "before the gate", and it cost a gate cycle.
- Merge main before starting web-json, even when `git log HEAD..main` shows nothing. I
  checked, saw that main had not moved, and edited web-json. The streaming branch then
  landed while my gates ran. I had to stop those gates, merge, rerun both specs
  `--since main` and gate again. The merge was clean, so the cost was one stopped gate
  run (about 5 minutes), not rework.

## Inefficiency

- The two-gate background job ran three times: once stopped for the merge, once failing
  on GCC, and once passing apart from the known `json_bench_smoke` timeout. Each run was
  about 10 to 15 minutes, mostly `deps` (88 s), tidy and the web-json standalone build
  (298 s). A linux-gcc build of `json_fields_test` up front (9 s) would have saved one run.
- `mutate.py` writes its log only at the end when redirected (buffered), so I opened the
  empty file three times while waiting. The notification is the signal; reading the
  file early bought nothing.
- The first `footprint.py diff` builds reported 0.5 s for hello_minimal: they had hit an
  existing build. The diff was still valid (+0), but nothing in the output says whether
  the "here" side was rebuilt from the branch.

## Rework

- Four json spec entries were `[INVALID]` on the first run:
  - two `return false;`/`return true;` mutants of `same_member` left `a` and `b` unused
    (`-Werror`): the rule says to write `(void)name;`, and I forgot it for a function's
    parameters;
  - two mutants broke every description, or the one empty description in
    `json_fields_test`, so the test no longer compiled. A compile-fail oracle
    (`json_fields_refused_N`) cannot kill those, because the compile pass first builds
    the mutated header in some unit from the database, here `json_fields_test.cpp`.
  I replaced them with mutants that keep every description compiling (`j++ + 1 < i`,
  later the recursion's two halves). WJR-2's fix line has no entry: no mutant of it
  compiles `json_fields_test`.
- A third replacement (`tuple<A..., refuse_unknown_t>`) was also invalid: it underflows
  `count` for the empty pack. I should have traced the arithmetic before running it.
- Two old web-json entries went stale because I rewrote the charset code they quoted.
  `--check-spec` (run by the mutate run itself) caught them. The first rewrite of one
  was invalid (`if (false)` made `value_equals` unused). Writing `cond && false` first,
  as the rule says, would have avoided that.
- A test case sent three POSTs through one fixture, and the store (2 slots) answered
  507 on the third. I split it into a fixture per send.
- The GCC fix (above) rewrote `repeats_member` and its two spec entries.

## The work product

- `repeats_member` is a recursion over the pack: O(n^2) comparisons at compile time,
  which is fine for descriptions of tens of members. It is in `detail` and tested at run
  time, mirroring `plain_name`.
- `has_content_coding` takes a span of fields rather than a `request_head`, so the fuzz
  target and a unit test can call it without building a request. The 415 for a coding
  writes its own response (`body_answered`) only to add `Accept-Encoding`. The reason
  phrase "Unsupported Media Type" is now in two places (web's `reason_of` table and
  `write_coded`), as "Content Too Large" already was. A `web` helper that writes a
  status with an extra field would remove the copy. It is not worth a shared-API change
  now.
- I put the content coding check in web-json, not in web for every body binding. It is
  correct today because web-json is the only body binding. A second binding (a form or
  bytes parameter) would need the same check. The streaming change's gather step in
  `router.hpp` is the natural shared place, and someone should file that when the second
  binding is planned.
- The fuzz target calls the header checks with no oracle beyond "no crash, no read past
  the end". Nothing cheap checks the verdicts without reimplementing them.

## Scripts and tools

- `mutate.py`'s compile pass picks one translation unit for a header. When the oracle is
  a compile-fail ctest (`*_refused_N`), a mutant that breaks other code using the header
  is reported `[INVALID]`, even though the oracle's own compile is the only one that
  matters. A per-entry `"compile": "oracle"` (compile only the oracle's command, or skip
  the pass when the oracle is a compile test) would have let me keep entries for the
  WJR-2 line and the "every description refused" mutants.
- `footprint.py diff --base main` could print whether each side was rebuilt or was
  already up to date with the right tree (a tree hash per side), so a 0.5 s "build" is
  trustworthy at a glance.
- Moving a review's spec entries into the components' specs was a small inline Python
  transform (drop `needs_patch`, strip `WJR-5:` from `why`, route by file). A
  `mutate.py --move-from SPEC --to-component` mode would make it deterministic. This is
  the third review in a week shipped with a `-mutations.json`.

## Instructions

- The brief said "tested at run time with a concept check per `.claude/rules/tests.md`".
  The property is over values (member pointers), not types, so a concept did not fit; a
  `constexpr` predicate called at run time did. The rule's wording ("a concept's refusal
  is tested at run time") could say "a concept's or `consteval` check's predicate".
- The worker brief's "Build linux-clang as well as linux-gcc" does not say when. For a
  template header, "at the first build" would have caught the GCC-only warning.
- `.claude/rules/tests.md` does not say that a compile-fail oracle's mutant must still
  compile the component's other tests. That is what the compile pass enforces, and
  it surprised me.

## Recommendations

- [script] `mutate.py`: let an entry whose oracle is a compile-fail test skip the generic
  compile pass, or compile only the oracle's command.
- [script] `footprint.py diff`: report per side whether the target was rebuilt, with the
  tree it was built from.
- [script] `mutate.py --move-from REVIEW_SPEC`: move a review's entries into the
  components' specs (strip `needs_patch`, route by file, rerun).
- [agent] Worker brief: build linux-gcc at the first build of a changed header template,
  not only at the gate.
- [rule] `tests.md`: a compile-fail oracle's mutant must still compile every other test
  that includes the header; mutate something that keeps valid uses compiling.
- [code] When a second body binding is planned, move the Content-Encoding refusal from
  web-json into web's body gathering.

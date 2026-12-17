# Self-review: 12g (j), fixing the arena review's ARR-1 to ARR-10

- Date: 2026-12-17
- Task: fix the adversarial review `plan/reviews/2026-12-17-arena.md`, findings ARR-1 to ARR-10, from its repro patch
- Plan item: `plan/phase-12g-showcase.md` (j), the ARR sub-items
- Branch: `worktree-agent-a80470ecde38452a3`, last commit 0ecf3dcd
- Merge commit: 6e10391c
- The lead's merge notes: merged cleanly onto main. No fixes were needed after the merge.

## Process

- Applying the patch and running each repro on linux-gcc first paid off. Three arena
  failures, one http failure and one http2 crash gave a fixed baseline before any code
  changed.
- I should have run the whole affected test list on both compilers right after the first
  commit, before insn.py and the mutation entries. Two failures only surfaced in the late
  component run:
  - linux-gcc `http_test`: a use-after-free in `serve()`, older than this work, that the
    arena's new serial writes made crash;
  - linux-clang `http_frames_awaited`: a frame budget exceeded by 8 bytes.
  Both would have shown in a two-minute run of `tools/check.py test http_test,http_frames_awaited`
  on each compiler. Neither changed the design, but they cost a commit, a second footprint
  run and a second round of reruns.
- I ran `footprint.py diff --base main` before merging main. Main had moved by 20 commits
  (the (i4) UEFI host and the pools), so the first diff was mostly their changes: about 15
  minutes wasted. Merging main before any `--base main` measurement would have avoided it.
- The http2 HEAD repro kept crashing after the library fix. With gdb, the cause was the
  test's own handler: it read `rq.path()` after its own take into a local freed the head.
  Before trusting a repro as the oracle, I should have read what it does after the take.

## Inefficiency

- The first component run (tests.sh) ran its linux-asan step with a list taken from
  `check.py list`. That list includes `http_frames`, which linux-asan does not register,
  so the step aborted before any asan test ran. I built the asan list by hand from
  `ctest -N`, which cost a second run of about four minutes.
- `mutate.py --spec ... --since main --estimate` selected 68, 95 and 133 entries (about
  4 h in total), because every entry whose file changed counts. I narrowed http and http2
  with a hand-written `--match` regex over the names I had touched. The arena spec still
  took its full 68 entries (about 60 min).
- The review's own spec could not run whole, because ARR-7 removed the line its entries 0
  and 1 quote. `--check-spec SPEC` checked all 142 tracked specs and reported 0 problems:
  specs under `plan/reviews/` seem to be outside its set, so the stale entries only showed
  when the spec ran.
- The rewrap tool defaulted to 100 columns on the http2 header and reflowed whole
  paragraphs. I reran it with `--width 90` to match the file.

## Rework

- The http2 failed_head mutants were INVALID twice. The first form (`return *c.head;`)
  leaves `taken` set but unused, which `-Werror` refuses under GCC. The cause was a missed
  rule: tests.md says to write `(void)name;` or keep the use in the expression. The fix was
  `c.taken && false ? taken : *c.head`.
- The `serve()` use-after-free: `serve_own` kept the arena_memory in a frame that ends
  before its connections do. The cause was a wrong assumption, in the old code and in my
  ARR-10 drain, that the memory outlives every arena over it. No test checked that,
  because the listener-closes path only ran in one test, with a stale heap read that
  happened to survive.
- Arena spec entries went stale three times as I reordered `rewind` and split the spare
  line. I recovered each time with `--check-spec` and re-copied `from`, but only after the
  edit.
- The lead made no fixes after the merge.

## The work product

- The http2 take flag lives in the slot (`slot_state::taken`), and `http::request` reaches
  it through a `bool*`. That pointer grew the awaited frame by 8 bytes and needed a budget
  raise.
  - Alternative: the request could point at a small `{arena, taken}` pair, which both
    servers own.
  - Benefit: one pointer instead of two, and no budget change.
  - Cost: touching every request constructor.
  - Worth doing only with the next change to `request`.
- The pulling handler's early take still loses its trailers (an open sub-item). Moving the
  head struct into the slot fixes it. The fix belongs with http2's next feature.
- `rewind` grew 7 % in insn.py ("rewind alone" 100.1 to 107.1), from the serial check and
  the min. It could check the serial only when a block was dropped (`to.blocks !=
  blocks_`): a rewind within the current page cannot be stale across release. Worth
  trying; an hour's work.
- `holds_in_child` in `vtr/testing/panics.hpp` is the right shape for crashing repros. The
  review's patch would have needed it from the start.

## Scripts and tools

- `tools/check.py test --component arena,http,http2 -p PRESET`: run every test the
  components register on that preset, skipping the names it lacks with a note. My
  hand-built lists and the aborted asan run would have been one call.
- `mutate.py --spec F --since main --changed-functions`: select entries whose `from` lies
  in a function the diff touches, not every entry of a touched file. It would have
  replaced my `--match` regex and turned 4 h into the roughly 45 min that ran.
- `mutate.py --check-spec plan/reviews/*.json`: include the review specs, or say they are
  skipped. Today it reports 0 problems on a spec whose entries do not apply.
- `footprint.py diff --base merge-base`: compare against the branch's merge base by
  default, or warn when main has commits the branch lacks. The 12g (h) self-review asked
  for the same.

## Instructions

- The worker agent file says "Merge main into your branch ... then rebuild and retest"
  only under "Before you report". The `--base main` comparisons (footprint, insn) need it
  earlier. A line under "Cost" would help: "merge main before any `--base main`
  measurement".
- tests.md, "Proving a test", lists the `(void)name;` form. A note on conditionals over a
  local would have saved the INVALID round: mutate the condition, not the return, when the
  local is otherwise unused.
- The brief listed tests by component, but not that `check.py list` returns names some
  presets do not register. The agent file's line "a hyphenated component's tests use
  underscores and are not found" does not cover the preset case.

## Recommendations

- script: `check.py test --component NAMES` that skips tests the preset does not register.
- script: a `mutate.py` selector for the functions the branch changed.
- script: `mutate.py --check-spec` covers `plan/reviews/` specs.
- script: `footprint.py diff` and `insn.py --base` warn when the base has commits the
  branch lacks.
- agent: under "Cost", merge main before any `--base main` measurement.
- agent: after the first fix commit, run the full test list of every changed component on
  both compilers before benchmarks or mutation entries.
- skill (adversarial-review): repros that may crash use `vtr::testing::holds_in_child`.
  Read what a repro handler does after an ownership transfer: it may be the reader of
  freed memory.
- code: check `rewind`'s serial only when a block goes back (insn +7 % today).
- code: a `{arena, taken}` pair per request, so the awaited frame budget returns to 1024.

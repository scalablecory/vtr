# Self-review: 11b prototype step 2, the parse library and the HTTP/1.1 head kernel

## 1. Header

- Date: 2026-12-16. Task: phase 11b's prototype, step 2 (logged in
  `plan/adhoc/io-prototype.md`): `libraries/core/parse` with the kernel vocabulary, the
  seam iterator, `check_splits`, and the HTTP/1.1 request head as a kernel equal to
  `http::head_parser`. Branch `worktree-agent-a98edf62984bc89ac`, final commit
  `8b3d653a` (main merged in).
- The lead's merge notes: `io-prototype` was moved to `8b3d653a`; main merged in is fine;
  no fixes were needed.

## 2. Process

- Order of the work: brief reading (07-parsing.md, 08-next-steps.md, decision 0054, the
  http parser and its bench), a work list and a design note committed first, then the
  whole kernel, builder, tests, fuzz target and bench written before the first build, then
  lint, then mutation entries, then the gates. That order was mostly right, but the first
  build came too late: I wrote the kernel as one dispatch function of about 240 lines and
  only learned at the first `source_lint.py` run that the limit is 150, which made me
  split it into per-state step functions after the tests already passed. The brief's
  rule ("run source_lint at the first build") was followed literally, but the first
  build was itself late. Next time: write one state of the kernel, build and lint it,
  then the rest.
- What I would read first: `head_parser`'s refusal order. Matching the exact order of
  refusals (too large, request line, entry budget, first field error, whole-head checks)
  was most of the design, and I discovered parts of it from test failures against the
  oracle rather than from reading `parser.cpp` up front (the leading empty line limit and
  the LF count used for the entry budget both came out of failed corpus replays).
- Testing against `head_parser` as an oracle from the start (the corpus replay at every
  split) was the best decision: it found every divergence quickly and with a concrete
  input.

## 3. Inefficiency

- The kernel's 241-line `run()` was written, tested, then rewritten into steps for lint:
  one full rebuild and retest cycle, plus re-reading the code to name each step.
- `tools/perf/insn.py` failed twice before it ran: it is not executable (`python3`
  needed), and its iteration count must be a multiple of the bench's case count; the head
  is 458 bytes (459 offsets with the empty cut), not the 480 the brief and `http_bench`'s
  case name say, so the first guess (4800) was refused.
- The whole gate took a long time mostly in the standalone build (274 s) and `deps`
  (71 s); both were needed. The `--only release` step first, then the whole gate, passed
  first time, which the step 1 self-review's lesson bought.
- A test file Write produced garbage once and had to be rewritten whole.

## 4. Rework

- The builder stored `const limits*`; a test passed a temporary (`{.max_head = 256}`)
  and the pointer dangled (ASan-visible, first seen as a wrong refusal). Cause: a wrong
  assumption that callers hold `limits` in a variable. Fixed by storing it by value.
- Two mutation entries were INVALID (unused parameters under `-Werror` once the body was
  mutated away); fixed with `(void)` casts in the mutant. One then survived (the pause
  check on an undecided CR at the head-size limit): a real test gap, closed with a
  257-byte head ending in an undecided CR at `max_head` 256. That gap would not have been
  found without the spec.
- A scratch-pointer expectation in the seam-join test was off by one (the joined token
  includes the leading space that trimming later removes). Wrong assumption about the
  builder's own join, caught by the test.
- Lint renames (one-letter parameters, a `t` member, an `out` name, a date in a comment):
  all mechanical, all after the tests had passed; the mutation spec was written after them,
  so nothing went stale.

## 5. The work product

- The semantic checks (`special_field`, host validation, target form, framing) are a
  mirror of `libraries/net/http/src/parser.cpp`. Two copies of RFC 9112's rules is the
  biggest debt; it is owner question 6 and should be resolved before step 4 lands the
  server on the kernel, not now.
- The deferred-error machinery (a per-byte skip state, a CRLFCRLF matcher, counting LFs
  for the entry budget) exists only to reproduce `head_parser`'s refusal order exactly.
  It is a fair share of the kernel's complexity; if the owner accepts "a refusal, not
  necessarily the same first one" (question 8), it could go.
- `request` views point into every buffer the head touched; the README says so, but the
  type does not express it. Step 4 has to make the reader keep those leases, which is
  the riskiest interface this step hands on.
- File sizes are comfortable after the split; `http1.hpp` includes its two detail headers
  at its end, which keeps the public header readable.
- The fuzz target and the corpus test share `fuzz/http1_oracle.hpp`, which is the right
  shape: one comparison, two drivers.

## 6. Scripts and tools

- `insn.py` should be executable and should take the iteration count from the bench's
  case shape, or print the valid multiple when refusing (it said only that the count was
  not a multiple). Saves one failed run per new bench.
- I ran `footprint.py diff` and then `nm | grep -c vtr::parse` on three files by hand for
  the "+0, nothing links it" claim. A `footprint.py absent TARGET NAMESPACE` mode (exit 1
  if any name in that namespace is in the image) would make that one command.
- A `source_lint.py --function-lengths FILE` preview while writing would have flagged the
  dispatch function at about 160 lines instead of after it was complete.

## 7. Instructions

- The brief said "763 ns for a 480-byte head"; the bench's head is 458 bytes. The
  `http_bench` case name carries the 480; worth fixing there so future briefs quote the
  right size.
- The agent file's "Before you report, merge main into your branch" conflicted on its
  face with the brief's "the branch does not merge to main until the owner's verdict". I
  merged main in and said so; the lead accepted it. A line saying that merging main *into*
  a prototype branch is expected would have removed the doubt.
- "Run `footprint.py diff --symbols` on a program that does not opt in at the first build"
  was followed only at the end here; for a new library nothing links yet the result was
  certain, so the rule cost nothing, but it could say that a new, unlinked component may
  run it once at the end.

## 8. Recommendations

- script: make `tools/perf/insn.py` executable and name the valid iteration multiple in
  its refusal.
- script: `footprint.py` mode asserting a namespace is absent from an image.
- code: rename `http_bench`'s "480-byte" case to the head's real size (458 bytes).
- agent: say that merging main into an ad-hoc prototype branch before reporting is
  expected.
- skill (new-library): for a kernel or state machine, build and lint after the first state,
  before writing the rest.

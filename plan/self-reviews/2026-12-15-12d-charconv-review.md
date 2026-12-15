# Self-review: the charconv adversarial review (2026-12-15)

- Task: an adversarial review of `libraries/core/charconv` and the callers moved onto it.
- Plan item: phase 12d, `charconv`, "An adversarial review of `charconv` in a fresh
  session".
- Branch: `worktree-agent-a7e544557659e366d`. Review commit `18c24fa8`, merged on main
  as `9dda5d9b`.
- The lead's merge notes: no conflicts; plan, docs_check and the indexes checked out. The
  lead asked for one recommendation: `--check-spec` flags review-spec entries whose filter
  names a case that only the patch adds.

## Process

The order worked. I read the four sources and the headers first, comparing them against
the Go algorithm they cite. I started the linux-clang test build in the background and
then wrote the exact-rational oracle. It ran 250k cases in about 12 s, and it was what
let me say "no wrong value" with confidence.

What I would change: write the mutants before the oracle. The surviving interval-end
mutants (CCV-1) were the only finding about the code's tests, and I could have had them
in the first ten minutes. The oracle confirmed correctness but found nothing.

I also wrote the harness twice: a scratch version, then a cleaned copy written into the
tree for the patch. It would have been cheaper to write it in `tests/` from the start and
let `review_patch.py` remove it.

## Inefficiency

- The first oracle run reported 149 "format mismatches". All were whole numbers written
  in full, which is `std::to_chars`' layout and an exemption I should have coded before
  the first run. That cost one rerun of about 3 minutes.
- My first Python search for the `upper_delta` witness had a needlessly slow
  decimal-expansion loop. It still finished, but it ran twice: once in scratch and once
  after I rewrote it for the tree (the second run took about 5 minutes).
- A shell redirect to `$s/worst.txt` was refused by the hook because of the variable in
  the path. I lost one call to it; the rule is already in the brief.
- I tried to commit the merge before running `plan.py resolve`, and the conflict-marker
  hook stopped it. I lost one call.

## Rework

- One mutant was INVALID: `count = count;` trips clang's `-Wself-assign`. I rewrote it
  as `count = count + 0 * limit;`. `.claude/rules/tests.md` lists the empty-body and
  unused-name traps but not self-assignment.
- One expected text in the new case was wrong: I wrote `6.999999999999999e+22` from
  memory. Python's `repr` gave `6.9999999999999996e+22`, and I fixed it before running.
  The cause is that I wrote the expected value before running the reference, which
  `tests.md` warns against.
- I had to reword the `why` lines of the review spec's entries 0 and 1. A `why`
  containing "survives" without `"expect": "survives"` is flagged by `--check-spec`.
- `--check-spec` still flags entries 0 and 1, because their filter names the patch's
  test case, which is absent until the patch is applied. I left them flagged and noted it
  in the commit message.

## The work product

- The report keeps its findings separate from its evidence, and every finding has a
  repro. One weakness: CCV-3 and CCV-4 rest on measurements I took off the measurement
  lock at load 4. CCV-4's direction is safe (the README understates the cost), but its
  figures are not lock-grade.
- The patch puts three search scripts in `tests/`, which only the CCV-1 and CCV-2 fixes
  need. Whoever lands the fixes should decide whether `upper_delta_search.py` and
  `worst_texts.py` stay (as evidence for the survivor entry and the README's hazard) or
  go under `tools/`.
- `exact_oracle.py` takes the probe path as an argument. As a ctest test it needs the
  probe built as a target (`vtr_example` or a test executable). The patch does not do
  that wiring.

## Scripts and tools

- `mutate.py --check-spec` on a review spec: it reports entries whose filter names a
  test case that exists only with the review's patch applied. Proposed: `--check-spec
  --with-patch PATCH`, which applies the patch to a scratch copy (or reads its added
  `TEST_CASE` names) before checking filters. Alternatively, a `"needs_patch": true`
  marker that skips the filter check. This would have saved a stale-looking spec at
  merge.
- A stack-usage helper, `tools/size/stack_usage.py SOURCE... [-p PRESET]`. It would
  compile each source with `-fstack-usage` at the preset's flags and print one line per
  function over a threshold, with callees summed where a call graph allows. I ran a
  10-file loop over two compilers by hand to check the README's KiB claims.
- An exact-rational reference for doubles has now been written twice (json's earlier
  review and this one). Proposed: one shared `tools/numeric/exact_double.py` (`nearest
  bits`, `value of bits`, `fixed digits`) that component tests import by path.

## Instructions

- The brief, "never glibc as the oracle for doubles", was the right push: the component's
  own tests break CLAUDE.md's floating-point rule and nobody caught it, so CCV-2 is the
  brief's doing. That rule could also go in `checklist-numerical.md` as a question ("what
  is each test's reference?").
- The skill says "a search harness written for the review is kept: it goes into the
  library's tests or `tools/`". Into the patch, or committed directly? I put it in the
  patch, so it lands only with the fixes. The skill could say which.
- `.claude/rules/tests.md`'s list of mutant traps lacks self-assignment (`x = x;` fails
  `-Wself-assign` under clang).

## Recommendations

- script: `mutate.py --check-spec` should apply a review's patch, or honour a marker, so
  that entries whose filter names a case only the patch adds aren't flagged STALE (the
  lead's note).
- script: `tools/size/stack_usage.py`, per-function stack frames at a preset's flags, for
  READMEs' "Limits and frames" claims.
- script: a shared exact-double reference module (`tools/numeric/exact_double.py`) for
  numeric tests and reviews.
- skill (`adversarial-review`): write the mutants of the decision branches before
  building a broad oracle; say whether kept search harnesses go in the patch or are
  committed.
- skill (`new-library/checklist-numerical.md`): ask what each test's reference is, and
  refuse glibc or libstdc++ as the verdict for doubles.
- rule (`tests.md`): add self-assignment to the mutant traps (`count = count + 0 *
  limit`, not `count = count`).

# Self-review: adversarial review of libraries/core/arena (2026-12-17)

- Task: the open sub-item "An adversarial review of libraries/core/arena" under phase 12g
  (j), step 1. Report `plan/reviews/2026-12-17-arena.md` (ARR-1 to ARR-10).
- Branch `worktree-agent-a9484a13eae407167`, last commit `eaac37a7`; merged on main as
  `afae47d1`. The lead's merge notes: clean, nothing to fix.

## Process

What found ARR-1 and ARR-2 was the brief's last bullet (the hand-off, where a
use-after-free had been found before), not the arena's own code. The arena's two files
took about a third of the session and gave mostly contract and comment gaps (ARR-3 to
ARR-10). The two bugs came from one question asked of each caller: after `take_arena`,
what does the server still read, and where does that live? Answering it took a grep for
`take_arena|with_arena|adopt`, then reading each server's code after the handler call.
http/1 had already answered it (it reads `is_head` and `keep_alive` before the call, and
has `failed_head`). The step that found ARR-1 was diffing that answer against http2:
http2's `handler_failed` comment says it mirrors http/1's, yet it has no `failed_head`,
and it reads `c.head->method` after `respond`. ARR-2 came from asking what
`failed_head`'s test (`held() == 0`) assumes, then checking that assumption against the
header's own sentence that the request's arena can allocate again after a take.

Done again, I would read the hand-off sites first. A use-after-free in a consumer costs
more than an arena comment, and the brief pointed there.

## Inefficiency

- I decided against the component's 53-entry mutation spec (~49 minutes by
  `--estimate`), which was right for "run only what you need". That should be stated as
  the default for a review whose brief limits runs, not left as a judgment each time.
- `tools/probe.py --link arena` failed to link: `default_pool` needs `allocators-hosted`
  (`take_system_chunks`). `--link arena,allocators-hosted` failed too, with the same
  undefined references. I gave up after three tries and put the ARR-5 probe into
  `arena_test` as a case instead, which worked at once. About five minutes lost.
- Repro filters: `tools/check.py test http2_adapter_test "h2 twin: a"` matched no case
  (the filter syntax was not what I assumed), so I ran the binary directly with a
  distinctive substring.
- Main merged 0114 steps 5 and 6 while I worked, so the `.patch` no longer applied.
  `git apply --3way`, a rebuild of three tests, a rerun of every repro and of the spec,
  then `review_patch.py --force` cost about ten minutes. Merging main before writing the
  patch would have saved the redo.

## Rework

- Mutant #0 (`n != 0` in `allocate_slow`) survived because the inline path serves every
  zero-byte request at a small alignment. I had written a test case for it before
  tracing the path. Tracing the oracle's input to the mutated line first (tests.md says
  so) would have shown it unreachable: that became ARR-7.
- In a `bool` lambda for `panics()`, `REQUIRE` does not compile; I rewrote the checks as
  early returns.
- The spec's `why` fields said "R6" and "R7" before the ids were fixed; corrected after
  the rerun.

## The work product

- ARR-1's repro crashes the whole `http2_adapter_test` binary (SIGSEGV) until it is
  fixed. A fixer applying the patch loses the binary's other results meanwhile. Checking
  `rs[0].body_size` against a request whose head is not read through a poisoned pointer
  is not possible here, so the crash stays. The report should have said plainly that the
  fix item must land with ARR-1's fix in the same commit.
- ARR-5's repro prescribes one fix (rewind accepts it) where the owner may prefer the
  header change. I said so in the report, but a repro that encodes a choice is weaker
  than one that only shows the behaviour.

## Scripts and tools

- `probe.py` could print the static libraries a component's link needs (from CMake's
  link interface), or accept `--link` of a component and pull its dependencies in. That
  would have saved the three failed links.
- `check.py test NAME FILTER`: say in its usage line how the filter is matched, or report
  the case names nearest to a filter that matched nothing.
- A `review_patch.py --rebase` that runs `git apply --3way` of the existing patch and
  rewrites it would make the merge step one command.

## Instructions

- The skill says to start the component's mutation spec "right after the first read".
  The brief said "run only what you need", and the worker file forbids building while
  `mutate.py` runs, so the skill's order makes repro builds wait. The skill should name
  the exception: when the brief limits runs, write targeted mutants for untested
  branches instead.
- The skill has no step for "a consumer of the component holds the risk". Here the
  dangerous code was in `http2`, outside the reviewed directory. Add a section 2
  question: for each ownership transfer the component offers (adopt, detach, take), read
  every caller's code after the transfer.

## Recommendations

- skill (adversarial-review): ask the hand-off question of every ownership-moving API,
  across its callers; and when the brief limits runs, prefer targeted mutants to the full
  spec.
- script (probe.py): resolve a component's link dependencies, or list them.
- script (review_patch.py): a `--rebase` mode.
- script (check.py): document or report the filter's matching.
- rule (tests.md): a repro that crashes its binary goes in a test file of its own, or is
  run in a forked child (`panics.hpp`-style), so the binary's other cases still report.

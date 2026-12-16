# Self-review: the http parse regression since d5389ca0

- Date: 2026-12-16. Task: phase 13k, "The regression stands today" (`http`).
- Branch `worktree-agent-a21fef80e713a54bc`, final commit f44e2ef6; merged on main as
  86f03568. The lead's notes: merged cleanly, push pending its checks; no fixes needed.

## Process

The order worked: count first, name the functions, write the finding into the plan, then
change code. Rebuilding old commits was cheap: `git archive REV | tar -x` into the
scratchpad, with today's `bench.hpp` copied in, then `cmake --preset linux-clang` and
`check.py build http_bench`. ccache made each old build about 10 s. I built four trees
(before 6b11b45b, before d5389ca0, d5389ca0, main). That gave a clean split between
6b11b45b, d5389ca0 and the later commits without bisecting.

What I would do differently: run `footprint.py diff` on the very first working version.
The first version inlined the SIMD count into four callers, at +915 bytes. Marking
`field_lines` out of line brought it to +380 and was also faster, but I only found that
after committing the first version. I also learned that `check.py test NAME "a,b"` takes
one substring, not a list, only after a run reported "no test case ran".

## Inefficiency

- `insn.py --filter` matches by substring. "minimal GET, keep-alive" also selects the
  "..., prepared head" case, and the binary then runs both in each callgrind run. The
  first count then reads as the sum of the two (6,486 instead of 3,357). I spent a
  while suspecting a 2x regression before I saw that `parse_head` was exactly doubled.
- `insn.py --base` prints only the new binary's per-function list, not a diff. I wrote a
  scratch script (`fndiff.py`) that imports insn.py's `callgrind` and `by_function` and
  diffs the two binaries by function name.
- callgrind's source annotation could not find `scan.hpp`, because the DWARF paths are
  relative (`../../libraries/...`). It needs `--include=<tree>/build/linux-clang`, which
  took two tries.
- Wall time: the two `collect.py --ab` runs took about 10 minutes under the lock at load
  1.1 to 2.0 (another worker was building). Acceptable, because instruction counts carry
  the claim.

## Rework

- The test file split: `http_test.cpp` passed its size limit once my case was added.
  I found that at the format step, after writing the case in place. Running
  `size_check.py` on the test file I meant to touch, not only on the headers, would have
  sent the case straight to a new file.
- The NEON mutation entry first carried a `filter`. On linux-aarch64 the test runs under
  an emulator, and `mutate.py` treats it as a script test there, which refuses a filter.
  The baseline failed and the run was refused; I reran it without the filter.
- The merge commit went out as `git merge main -m "Merge main"` without the attribution
  lines. I amended it. The rule names only conflicted merges, so a clean merge is easy to
  miss.

## The work product

- `count_lf` sits beside the other scans, with portable, SSE2 and NEON versions and the
  same differential tests and fuzz. That is the right shape.
- The two `[[gnu::noinline]]` attributes are a tuning that depends on the compiler. They
  are measured on Clang x86-64 only. NEON's value scan is still inline and unmeasured
  (no callgrind for AArch64 here).
- `field_lines` still scans the head a second time. Counting line feeds inside
  `locate()`'s scan would remove that, but the scan resumes across feeds, so the count
  would have to be kept across them. It is worth about 1,000 instructions on a 4 KiB
  head; not worth it now.
- The round trips' remaining cost has two parts: the arena's acquire and release plus
  the head copy (about 240 instructions), and the later commits (295). It is filed as a
  sub-item. Of the first part, the copy is required by the owner's direction; acquire and
  release could be cheaper only by keeping an arena across keep-alive requests, which
  changes what the source decides.

## Scripts and tools

- `insn.py --diff OTHER`: a per-function delta between two binaries, sorted by absolute
  change, names shortened (`connection<...>::` folded). It would have replaced
  `fndiff.py`, which I ran three times.
- `insn.py --exact` (or anchoring the filter on a full name): so that a case whose name
  is a prefix of another's is counted alone. Today the count is silently a sum.
- `tools/perf/at_commit.py REV TARGET` (the quiet-benchmarks review proposed one): it
  would do `git archive`, copy today's harness in, configure and build, and print the
  binary path. I did this by hand four times.
- callgrind annotation of an inlined header: a `--lines FUNCTION` mode in insn.py that
  passes the right `--include` and prints that function's hottest source lines.

## Instructions

- "A merge that stops on a conflict is committed with `-F FILE` carrying the attribution
  lines": a clean `git merge` needs them too. Say "every merge commit".
- tests.md tells a cross-only entry to carry a `preset`, but not that an emulated test
  takes no `filter`. Add that sentence.
- The brief's "Measure by instruction count. Wall time only if the machine is quiet" was
  clear and right: the instruction counts settled every question, and the wall time only
  confirmed them.

## Recommendations

- script: `insn.py --diff` and an exact-name selection (above).
- script: `at_commit.py` for building a benchmark at an old commit with today's harness.
- rule: tests.md, a mutation entry with a cross `preset` whose test runs under an
  emulator takes no `filter`.
- agent: "every merge commit carries the attribution lines", not only conflicted ones.
- agent: run `size_check.py` on the test files a change will touch, not only the
  headers.

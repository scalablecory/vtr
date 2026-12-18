# Self-review: 11b prototype step 2 (parse library, request head kernel)

- Date: 2026-12-18
- Task: phase 11b, "The prototype", second item: the `parse` library and the HTTP/1.1
  request head as a kernel, beside `head_parser`
- Branch: `worktree-agent-a701eeb205b7c4907`, last commit fba4746a; merge 64731514
- Lead's merge notes: a clean merge with no fixes

## Process

- I would have put the field rules in `include/vtr/http/detail/` from the start. Moving
  them to `src/` first failed `ci.sh deps`, because a quoted include outside `hal/` is
  refused. That cost a second move and a second rename of the mutation entries.
  `ci.sh deps` should run right after the first http commit, not at the end.
- The entry-block sizes (`min_first`, `max_first`) were tuned after the tests were
  written. The budget test and the entries-move test then no longer reached their paths
  and had to be rewritten. Fix the sizes from the benchmark first, then write the tests
  that depend on them.

## Inefficiency

- The standalone step of `gate http` took 144 s to build. It ran because CMake files
  changed, so it was expected, but it was the longest step of the gate.
- Most of the context went on mutation runs over 26 entries; two of the mutants were
  invalid on their first run.

## Rework

- `exact_arena` crashed with a segfault: its buffer was freed before the arena's
  destructor ran. Member order was the cause, and no check flags it.
- At first a `check_splits` lambda returned `bool`, which would have hidden a mismatch on
  the whole head. It now returns the outcome, and the test also checks the whole head
  separately.
- Two mutants were invalid because they did not compile or were folded away. I rewrote
  them as `& 0` and `(void)x, false` forms.
- The move of `host_table` tripped `source_lint` on old defects: a short name and a date
  in a comment. I fixed them and pruned the ratchet.

## The work product

- The split case costs +3.6% in instructions. Its cost is in `seam_iterator`'s
  per-character segment check. A fast path that runs the pointer instantiation up to the
  segment end, and uses the seam iterator only for the last token, would likely remove
  it. Do this in step 3, where the parser becomes the server's.
- `request_parser.cpp` mixes entry growth, copying of split tokens and rebase. When step
  3 deletes `head_parser`, split it into a growth file and a parser file.
- Both differential oracles live in `fuzz/request_oracle.hpp`, and the test includes it
  from there. That works but is an odd place; it goes away when `head_parser` does.

## Scripts and tools

- I reran `mutate.py` over a spec after editing lines that entries quote, then fixed
  stale entries by hand. Proposal, `mutate.py --relocate FILE`: rewrite entries whose
  quoted line moved within the same file and print only the entries it could not place.
- `insn.py --filter` matches by substring, so benchmark names had to be chosen to avoid
  clashes. Proposal: an `--exact` mode.

## Instructions

- The worker file says "Run `tools/lint/source_lint.py` on every new or moved header".
  It does not say that a moved block's old defects become yours. One line would have
  saved a lint round.
- The brief's 480-byte head is 456 bytes in the benchmark. A brief should quote the
  benchmark's own name for a number.

## Recommendations

- rule: run `ci.sh deps` after the first commit that adds an include or a file in an
  existing library, as well as after a new library's first commit.
- script: `mutate.py --relocate` (above).
- script: `insn.py --exact`.
- prompt: briefs quote measured inputs by benchmark name, not by a size from memory.
- code: in step 3, a pointer fast path within a segment for `seam_iterator`.

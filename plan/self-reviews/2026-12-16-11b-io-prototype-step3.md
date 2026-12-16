# Self-review: io-prototype step 3, `uring::tcp_exchange_stream` with a buffer ring

- Date: 2026-12-16
- Task: step 3 of `plan/adhoc/io-prototype.md`: a kernel-socket `io::stream` (decision
  0054) receiving through a provided buffer ring, with the exchange suite on loopback,
  measures against today's `tcp_stream`, and the uring gate.
- Branch: `worktree-agent-a214030c5b26f98d1`, head `c8024bdb` before this review.
- Merge: not merged yet. Before taking the branch, the lead sent back four points:
  1. My report's instruction figures had their labels reversed. The plan's table was
     right; the report was wrong.
  2. A whole gate at the final commit.
  3. The allocators tests on clang and the allocators spec after the union.
  4. This review.

## Process

- The order that worked: buffer_ring first, then the stream, then the suite, then the
  mutation entries, then measures, then gates. I should have run `gate uring --only lint`
  as soon as the benchmark cases existed. The first full gate (about 6 minutes) failed only
  on clang-tidy's `bugprone-infinite-loop` in two `while (done < 2) r.wait(...)` loops in
  `uring_bench.cpp`. `--only lint` takes 30 s and would have shown it before the long run.
- I read decision 0054's stream contract and the exchange suite's header before writing
  the stream, which paid off: the suite's 17 cases passed with two fixes.
- I measured system calls with `strace -f -c` and instructions with `insn.py`. I should
  have run `insn.py --by-function` in the same pass. The lead had to ask where the
  difference goes, and that answer was a single 3-minute run.

## Inefficiency

- The full gate ran twice: once failing on lint, and once at the end because the rule is
  a whole gate before reporting. The fix between them was a one-line loop change.
- The first mutation batch of 31 entries found four survivors and one hung mutant (#50)
  at once, because I wrote all the entries and then ran them together. Running each
  entry right after its test, as `tests.md` says, would have shown #35's weak test
  earlier. The suite's panic case passed on the destructor's panic, not the read's.
- `check.py test ...,io_stream_test` failed: no such test exists, so I had guessed the
  name. `check.py list --exact` would have named `async_io_stream_test` and
  `simulation_stream_test`.
- The source_lint pass came after the first build. The short names (`r`, `l`, `f`) and
  the missing type comments cost a round of edits. The hook refused a scripted rename,
  so every rename was an Edit.

## Rework

- The report reversed the instruction labels. It read as if the exchange stream ran
  3104.8 instructions per request against 2502.6, -19.4%. The plan's table had the
  columns right (`tcp_stream` 3104.8, exchange 2502.6). The cause: my context summary
  wrote the pair in the opposite order to the table, with no labels on the numbers, and
  I copied it into the report without reopening the table. Rule for next time: copy a
  number into a report from the file that records it, with that file's labels.
- Two release-step failures:
  - The CHANGELOG did not name the README's new Known hazards.
  - Then a hazard name wrapped across two CHANGELOG lines, and the check is a substring
    match.

  Both are documented check behaviours that I learned only by failing them.
- `ci.sh deps` refused decisions 0053 and 0054 cited in `hal/linux/uring/` without
  their Governs lines. The worker brief states this rule ("The first time you cite a
  decision record in a new place"). I missed it.
- The mutation entries:
  - #35 was retargeted to a new test that exits right after the second read.
  - #50's `to` was rewritten: the first version hung, which counts as invalid.
  - Three entries were marked `survives` with reasons.
- Merging main conflicted in the allocators CHANGELOG and spec. The conflict came from
  io-prototype's spill_arena against main's chunk providers, both of them other
  workers' files. `mutate.py --union` handled the spec. The CHANGELOG was resolved by
  hand, keeping both entries.

## The work product

- `tcp_exchange_stream` is 328 bytes, 256 of them a `::iovec[16]` batch array in every
  stream. Putting the iovecs in the send's slot payload, or a smaller batch, would bring
  the stream under 100 bytes. Worth doing in step 4, once a server with many connections
  shows what batch size it uses.
- The send's completion hook runs before the ring frees the slot, so the batch queued
  behind a send needs a second slot. A hazard in the README. A ring change (free first,
  then run the hook) would remove it. Not done here because it touches every op.
- Six surviving mutants. Three are checks that only save a submission, and that is
  correct. #40 (a receive winning its cancel's race) and #48 (the offset of a
  resubmitted short send) depend on the kernel and cannot be tested on loopback. A
  scripted-ring test double would reach them; the tree has none for uring.
- The test file has 28 cases in one file. The exchange suite runs through one fixture.
  That shape is good, and size_check has room.
- `loopback_pair` in the test and `loopback_fds` in the benchmark are mirrored copies.
  Extract them into a `tests/` helper once a third user exists.

## Scripts and tools

- `insn.py` prints one block per benchmark with no labels on the comparison. A mode
  that prints two benchmarks side by side (`--pair A B`), labelled, with the per-function
  difference, would have given the by-function paragraph in one call. It would also
  have made the reversed figures impossible: the labels would have been in the output I
  copied.
- `check.py test` on a guessed name: it already suggests similar names, which was
  enough here.
- `gate --only lint` before a whole gate, when a change adds a benchmark or a new
  translation unit: tidy is the step most likely to fail, and it is cheap.

## Instructions

- The brief said "footprint +0 on hello_web, checked with nm". That was clear. The
  rules do not say which hello_web: the images do not link uring, so only the Linux
  `hello_web` can show a change. A line saying "the host the component links into"
  would save the search through CMake.
- The worker file says "Before the first whole gate of a new or changed component, run
  `--only release`". Adding `lint` to that line would have caught the failure the first
  gate hit.

## Recommendations

- Rule (vtr-worker agent file): copy each number into a report from the file that
  records it, with that file's labels, never from memory or a summary.
- Agent: before the first whole gate, run `--only release,lint`, not only `release`.
- Script: `insn.py --pair A B` with labels and the per-function difference.
- Code: in `uring::ring`, free a slot before running its `on_terminal` hook, so a hook
  can resubmit into the slot it just used. That would remove the exchange stream's
  second-slot hazard.
- Code: move the exchange stream's iovec batch into the send's slot payload (step 4).

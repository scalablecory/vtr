# Self-review: 12k, items 3 and 11 (memory functions in images; ThinLTO)

## 1. Header

2026-12-28, the Windows PC. Items 3 and 11 of `plan/phase-12k-review-speed-findings.md`,
branch `worktree-agent-a327bd992c1ae2028`, final commit 35a5c9d96. The lead merged it
without conflicts; the merge commit was not on `origin/main` when this was written, nor
were the results of the checks after it. The lead's notes: N-new became N171, and the
question why the first rows of `http_bench` were missed.

Result: toolchains and runtimes unchanged, no ThinLTO preset, and one change that no plan
item had named: `charconv`'s `format_decimal` without `memset` and `memcpy`, 59 of the 125
calls that an answer to `/` made.

## 2. Process

- The brief's order (disassemble, count, then decide) was right and gave the result. The
  static list showed 640 calls of a constant size and pointed at the compiler's flags.
  Only the count for each request, with return addresses and sizes, showed 30 `memset`s of
  no bytes from one function. I would count first next time and disassemble what the count
  names.
- I built the variants of (a) in four forms before I had worked out what they could gain
  at most: 21 to 58 calls at about 2 ns are 0.05 to 0.1 us of a request's 10. That line,
  from the count and the first times, ends (a) before any variant is built.
- Item 11 should have begun with the two sizes and `http_bench` alone. They decided it;
  the hazards were looked at in an image that was 11.3% larger already.

## 3. Inefficiency

- The forced header with `memcmp`: the image was 120 KB smaller, which I took for a gain
  until it panicked at boot. A size that falls by 7% through inlining small calls is a
  fault until explained.
- `boot_smoke` and 15 other images were built with LTO by a list of names in one call; the
  link error was then found in its log. That was cheap.
- `check.py build --at` refused an `--out` under `build/`, which cost one call; so did a
  test name that I copied from a line I had cut myself (`web_client_cost_run`).

## 4. Rework

- **`http_bench`'s first rows (the worst of it).** I ran `insn.py` over 22 benchmarks,
  with a time run behind it in the same command. The harness left out the start of the
  output and said so in its first line, "earlier output omitted", with the path of the
  whole. I read the 17 rows that were there, all of scans and round trips, and wrote to
  the lead that "the pure parsing loops" gain 0 and that the item ends without a preset.
  The five missing rows were the ones that parse a request head: -2.6 to -7.6%. The lead
  agreed on that wrong basis. I found it ten minutes later, only because the provisional
  times showed -11 to -14% where I had said 0.
  - Cause: not the cut alone. The notice was there; I had a sentence in mind that the
    visible rows fitted, and I did not ask for the row that would have contradicted it.
    The name "parse" was in no row that I saw, and I wrote about parsing.
  - What would have shown it: a last line of the tool, "22 benchmarks: median -2.4%, from
    -7.6% (NAME) to +0.7% (NAME)" (the figures here are only the shape). The end of an
    output survives a cut. And a rule for the writer: a sentence about a group names how
    many rows it has, and that number is compared with the program's.
  - The measure (which rows count towards 5%) was also set only after that correction. The
    item said "`http_bench` under 5% faster" of 22 rows that go from -18% to +2%. It
    should have been fixed before the first run.
- **`format_decimal`** was written three times: a branch around the empty fill (+16 bytes
  of hello_web), a counted loop that Clang unrolled (+80), and the loop that landed (-32).
  The footprint diff after each edit showed it at once.
- A mutation entry did not build, since a `static_assert` in the test caught it first
  (`commit_checks.py` said so in 3 s).
- Two figures in my first message to the lead were wrong (4 to 15% for 10 to 15%, about 60
  calls for 34 to 78): written from memory and not from the count's file.
- The window's script ran out of time in its last round. I had priced a round of three
  images at 66 s from memory of an older run, and gave two rounds 150 s, which leaves
  nothing for the boot of a slow one.

## 5. The work product

- `format_decimal` is smaller, faster and has one path for run time and constant
  evaluation. No fresh reader has seen it. Its proof is 5 mutation entries and the tests
  at the limits.
- The counting runtime is not in the tree, so the table in item 1 cannot be made again by
  one command. N171 asks for the tool; until then the table is a record, not a check.
- Nothing stops an empty `memset` for each number from coming back in another writer. The
  instruction count of `charconv_bench_counts` guards this one alone.

## 6. Scripts and tools

- `insn.py`: the summary line above, with the number of rows, the median and both ends.
  `collect.py --ab` needs the same: the lead and I each worked out the median by hand.
- N171, the count of calls by return address. Its scripts were run about ten times here.
- `lock.py` for a list of parts: hold the lock once, record the load before and after each
  part, stop at a total time and name what was left out. I wrote it as a shell script.

## 7. Instructions

- "Never filter a check's output to its last lines" covers what I cut, not what the
  harness cuts. It lacks: when the output says that a part was left out, the file is read
  before anything is said about the run.
- "A report's numbers are copied from the file that records them" is about the report. My
  three wrong figures were in messages, on which the lead decides sooner.
- The rule to fix a measure before the numbers is in no file that I found; the lead
  praised it as if it were my idea. It belongs in the `measure` skill.

## 8. Should a finding that rests on a guess become a plan item?

Claude's reading, from two cases. Not as an item with a change in it. Item 3 stood in the
plan with a change, a budget and a decision record to come, on a reading of flags. Item 11
said "**Basis:** a guess", which was honest, and still had a preset as its change. Both
ended without that change.

- Before it becomes an item, a guess gets one look, in this order: **how often** (count it
  on the path that matters), **how much at most** (the count times a measured or known
  cost, against the whole), **where** (disassemble what the count names), and only then a
  trial. Counting comes before disassembling: the static list was long and pointed at the
  wrong thing.
- When the upper bound is under the item's own threshold, the finding is closed with that
  number in the review. For (a) this was 1% of a request against a threshold of 5%.
- The look is worth its time even so: the empty `memset`s were in no finding. So it is a
  task of its own, "count and bound", with a limit of time, and not a reason to drop
  guesses.
- Where the count needs a tool that does not exist, the item is the tool.
- Item 11 could not be bounded beforehand; there the trial is the look, and the item
  should say only "try, two numbers, stop", with the measure named.

## 9. Recommendations

- **script** (`tools/perf/insn.py`, `tools/bench/collect.py --ab`): a last line with the
  number of rows, the median and the two extremes by name.
- **agent** (`vtr-worker.md`): output that says that a part was left out is read from its
  file before a sentence is written about it; numbers in a message come from the file too.
- **skill** (`measure`): the measure and its threshold, with which rows count, are written
  down before the first run.
- **skill** (`adversarial-review`): a speed finding on a guess is filed as "count and
  bound", without a change, and becomes an item with one when the bound is over its
  threshold.
- **script** (N171): the count of calls for each request in an image.
- **prompt**: a window's script prices each part from a run of that part, with a third to
  spare.

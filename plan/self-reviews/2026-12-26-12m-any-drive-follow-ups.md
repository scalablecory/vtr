# Self-review: the two follow-ups of 12m's `any-drive`

## 1. Header

- Date: 2026-12-26. After `2026-12-26-12m-any-drive.md`, whose batch these end.
- Task: first, the tree looked at for the fault of `exec::run`, and the 45 KB of
  `kernel_guides_note_demo`; then the benches, which showed that a call had become slower.
- Merges: `cf151cb10` as `9ef5d46ea` (a reader found nothing), and `fad7b0c2e` on the
  lead's line, with a conflict in `PLAN.md` alone.
- Open: `drive_bench` and `any_drive_bench` wait for a quiet window, for the READMEs.

## 2. The 22 % that nobody saw

`fat::same_name` got its present form with `9f795e681` at 05:29, and drives took every
alphabet with `d02fdf1f1` at 06:17. It looked up the capital of every letter by a search,
also of letters that were equal. A `keep()` took 19 to 22 % more instructions, a `load()`
10 to 29 %. A gate, a reader and a round of checks passed it, and the benches found it at
17:15, by chance: drive's README had numbers of the day before to compare with.

Why each was blind:

- **I** did not count. The agent file asks for it: "A change to a hot function is timed,
  old against new, at its first build". I took a name's comparison for a small thing
  beside the frames and the bytes, which were the item's subject, and which I did measure.
  The commit message lists what had not run yet, and says nothing of speed.
- **The gate** has limits for frames and for what a program links, and none for work. The
  bench's smoke test only shows that it runs.
- **The reader** was asked what the code answers. The answers were right.
- **`fat_bench` would not have shown it either.** `fat`'s default knows A to Z; it is the
  drive that takes every alphabet. The count has to be where the choice is made.

What would have shown it: `insn.py` on `drive_bench` against the merge base, at the first
build. The base took 24 s to build, and the counts 5.6 s.

A cheap form for the gate is a file of counts beside `frames.json`, compared on
linux-clang (`plan/tools.md`, the request `N-new` on counted instructions):

- **Cost:** 5.3 to 5.6 s for the four cases of 64 bytes, so about 1.4 s a case. The base
  is not built, since its counts are in the file, and the bench is built for its smoke
  test anyway. The tree has 161 bench programs: with five cases each that is 19 minutes,
  so it is for the component that is gated, and for those whose README has numbers.
- **Bound:** 5 % over the file's count fails. Three runs of one binary at 300 iterations
  differed by less than 0.01 %, and the smallest of the four slowdowns was 10 %. Growth is
  not forbidden: the commit raises the count and says what for, as with a frame.
- **The iterations are fixed**: 30 in place of 300 changed one count by 1.9 %.
- **Not known:** whether another processor gives the same counts. `memset` and `memcpy`
  are chosen by what the processor has, and `memset` alone is a quarter of a closed
  `load()`.

## 3. Process

- The per-function count named the cause at once. A bisection had been planned, over a
  list of 56 commits, and was not needed. Count by function first.
- I had already written the text that called the slower numbers the state of things, with
  "the cause was not looked for". The lead's message stopped it. A number that is worse
  than the one it replaces is a question, not an update.
- For the 45 KB, the count of copies came first (three drives in one image), and gave the
  repair. The symbol list alone showed hundreds of small growths.
- The scan ran for 35 minutes beside other work, and found nothing to repair. Its one
  control was the known fault, which it finds.

## 4. Rework

| what | cause |
|---|---|
| the demo's stick type, built, measured and taken out | an include of another component's `examples/`, which `ci.sh deps` refuses; the rule is in my own list |
| the gate failed at the 32-bit link probes | GCC 15 and 16 crash on `co_await (this->*member)(...)`; `precheck` after the first commit would have said so in a minute |
| the first gate took 32 min 36 s | four components in one call, with the scan's price not looked at; the next was cut into 18, 10 and 1 minutes |
| `free_bytes()` measured by a scratch program | the lead wanted a case in the bench, which is what a README's number needs |
| the bench case written twice | the first took memory by `mmap`, an OS call in a library's directory |

## 5. The work product

- Readers and writers are told apart by a pointer to a member that a reading call leaves
  null. It costs a member in each drive, and a comment to be understood. Two classes, one
  over the other, would say it in their types. Not worth doing now: the test holds it.
- A program with two types of device still has nearly all of a drive's code twice. That is
  the larger part of what is left, and an open item.
- `upcase` still has the ASCII letters in its table, which its own first line answers.
  Six bytes; harmless.

## 6. Scripts and tools

- A file of counts, as above (`N-new`).
- `scan_tree.py`, which looks through the tree's IR for tail calls beside an elided frame,
  is in my scratch directory. Should Clang be changed for a newer one, it is worth a run.
- `footprint.py diff` without `--symbols` wants two files and ends with an error. I lost
  two background runs to that, since I had filtered the output for the lines I expected.

## 7. Instructions

"A change to a hot function is timed, old against new, at its first build" is right and
was not enough: "hot" is a judgement, and I judged wrongly. A rule that needs none: a
component whose README has numbers is counted when it is gated.

## 8. Recommendations

- [tool] The file of counts, for components with numbers in their README.
- [agent] Until then: "a batch that changes a library with a bench runs `insn.py` with
  `--base-rev` once, before its gate, and names any case that grew by over 5 %".
- [prompt] A reader of a change to a hot path is asked for its cost too, not only for its
  answers.

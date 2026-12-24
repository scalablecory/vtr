# Self-review: the batch `fat-defects`, with the pilot guide of `fat`

## 1. Header

- Date: 2026-12-24. Task: the defects of `fat` that its usage guide found, and the
  corrections a sceptical reader asked for. Plan item: 12m, "`fat` keeps synced data when a
  power cut tears a directory sector"; the guide is 12l's batch 7, pilot.
- Branch `fat-defects`, from `usage-storage` at 874226ab9. Written before the merge, with
  the final report: the lead's merge notes are not in it.

## 2. Process

- I would run the fuzz replay as soon as `repair_options` compiled. I gave the fuzz target
  its second repair after the unit cases passed, and it then found that a copying
  repair lost a file: a directory's chain ran into the file's, and the pass repaired
  "entries" in the file's bytes before the copy was made. The fix moved the copy in front of
  the pass and removed a function, so that part was written twice.
- The first design changed files while it walked the tree. The rule of this checker is
  "decide before you change anything", which its own header says. I should have asked of
  the design whether it keeps that rule.
- I would build `vtr_freestanding_probe` at the first build, as the worker file says. It
  instantiates `checker` by its template argument, which I had changed from `bool` to an
  enum. I found it at the end, with `git grep` for `fat::`.
- The guide taught things that destroy data (`is_blank` as leave to format; a read error
  taken for a missing file). My own test list for it had power cuts and full cards but
  neither a card of another system nor a failed read. Both took the reader minutes.

## 3. Inefficiency

- The first sweeps had too few hits to prove anything (2 in 5000). Cutting only the write
  that matters, with a tear for certain, gave 20 to 150 hits in seconds. That came after
  several runs of larger and larger sweeps.
- `check.py build -p a,b` fails, while `footprint.py` takes a list of presets.

## 4. Rework

- The options of `repair()`: once, section 2. Cause: a design that broke the file's rule.
- Two of 33 mutants survived at first. One test's directory ended before the file's bytes
  that the case was about, so the case passed for the wrong reason; the other compared a
  cost at a moment when nothing was dirty. Cause: I had not traced the input to the line.
- The first footprint diff came after the gate, though the worker file asks for it at the
  first build. It showed that programs that only check paid for the options of a repair:
  `run()` split in two, a file's settling moved into a coroutine of its own, and a field in
  what `chain()` returns. That rework (the loop in `run_all()`, the counting inline, the
  field conditional) cost a second round of tests, mutations and gate. `checker` for a
  check is now 200 to 400 bytes smaller than before the batch.
- The new default cluster size broke tests which relied on one-sector clusters by leaving
  the option out. The harness now says it.

## 5. The work product

- `checker` has three jobs in one template, and the options' state is a member that is
  empty for the others. A program that does not use them has none of their code, but
  `check_impl.hpp`, `check_claims.hpp` and `check_settle.hpp` have to be read together. A
  survey that gives a list of decisions, and a pass that carries them out, would read
  better. Not worth doing now.
- The plain `repair()` can still empty the older of two equal claims. I kept it, because
  copying takes free space and writes that its callers have not asked for. If the two-step create of the 12m
  item is built, such claims no longer come from a power cut, and the question is gone.
- `fat_log.cpp` is 307 lines, of which the guide shows about 150. The half that finds the
  file system belongs in the library (`fat::first_of`, in 12m).

## 6. Scripts and tools

- `tools/frames/frames.py list --nested` prints each level of the tree. For "what is this
  frame made of" I filtered by hand to the first level. A `--depth N` would do.
- A sweep that cuts one named write (the directory's sector) with a certain tear is in
  `tests/fat_torn_test.cpp` (`tear_last_write`). `exfat` wants the same. It could go to
  `vtr/block/testing/`.

## 7. Instructions

- `usage-guide`, section 2, "Run the code that people will copy on other input than
  yours", lists empty, zero and stop at every wait. For storage it lacks: a medium that
  somebody else wrote, a read that fails once, and a medium that is full.
- `vtr-worker.md`, "A new or changed library is also built on a 32-bit preset ... at its
  first build": right, and I did it last.

## 8. Recommendations

- skill `usage-guide`: a line for code that erases or overwrites. Each such call in a guide
  is behind a person's decision, and is run on media with somebody else's data on it.
- skill `usage-guide`: for each `if (!x)` in the copied code, list the errors that reach it.
- script: `frames.py list --depth N`.
- code: `tear_last_write` in `block`'s testing headers when `exfat`'s guide is written.
- code: `fat`, the two-step create (12m), before anyone relies on the plain `repair()`.

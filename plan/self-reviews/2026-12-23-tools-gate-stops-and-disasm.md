# Self-review: a gate that stops, what a test run says, and a grown function read

## 1. Header

- 2026-12-23. `plan/tools.md` B7, B8, B13, B15, C4, C6, C18 and D3. Brief: the lead's
  message for batch 10.
- Branch `tools`, from 80bb35d77. origin/main had nothing newer to merge at the end.
  Written before the lead's merge, at the lead's request.
- The lead's notes: a gate that stops never looks like a pass and names what did not run;
  add lines, do not change those that scripts read.

## 2. Process

- Each request's text was read against the code first. That found two defects nobody had
  filed: a release check whose preset could not be configured was left out without a word,
  so that a gate could pass; and `test_excerpt` compared the starts of lines that
  `ctest -V` numbers, so a failed check's values never reached the summary.
- D3 was tried on the lead's case before a test was written, then on images of the same
  program from other worktrees, for each architecture. Those pairs showed what "only
  moved" looks like on AArch64 (`adr`), RISC-V (`auipc`, and `mv` for low bits of zero)
  and Cortex-M (data words). Fixtures written from the x86 case would have had none of it.
  I would do the same again: two builds whose functions should be the same are the test.

## 3. Inefficiency

- One trial of D3 ran for over two minutes on the RISC-V probe: a demangler process for
  each of 750 functions, and the LLVM tools asking a debuginfod server for each image. The
  second is a known trap of this machine (74 s against 913 s for `ci.sh deps`), and I
  still met it as a mystery. The tool now drops `DEBUGINFOD_URLS` itself.
- `test_check_build.py`'s fake `run` never wrote its log, so the first code that read the
  log failed there and not in the code under test.

## 4. Rework

- **8ed073262 broke a test.** `contain.py`'s supervisor takes one more argument now, and
  `test_mutate_held.py` starts it by hand. I ran that test before the commit and joined
  nothing to its result; b77292ef4 repairs it. `commit_checks.py` runs no unit tests, and
  I had not searched for who starts the file.
- The first real gate failed in deps: `test_mutate_contain.py` ran mutate.py in the
  checkout, which reads every uncommitted file, and this file was one. Batch 7 had moved
  the other tests of that kind to a repository of their own and missed this one, since
  it failed only with an uncommitted document beside it. The gate stopped after 40 s and
  named the eleven steps it had not run.
- D3 first listed a function whose parameters had changed as one gone and one new: the
  very case it was asked for. Pairing by the name without parameters came second.
- A generator read twice made `demangled` return nothing, and the tool said that REGEX
  matched no function. No test existed yet; the real image showed it.

## 5. The work product

- `tools/check.py` is over 1,700 lines. The part that runs one test and words its outcome
  (`run_one_test` to `ended_notes`, `test_excerpt`, `show_lines`) reads as one file.
- The line on a kill for memory rests on a count for the whole machine. It has been seen
  only with a fake count: this machine has no user systemd to limit a test's memory.
- The peak resident size is that of the largest process, and ctest's own 16 MB hides
  anything smaller.
- D3 does not tell unnamed data from other unnamed data: an instruction that now reads
  another string shows no change. Comparing what the addresses hold would.

## 6. Scripts and tools

- "Which tests start this script by its path" was a `git grep`, made too late.
  `commit_checks.py` could name the test files that mention a changed tool and are not in
  the commit.
- A mutation entry's `cmd` is the same line in each entry of a list; a default at the
  head of the spec would shorten it.

## 7. Instructions

- `.claude/agents/vtr-worker.md`: "a gate's tests run before its lint, so a lint failure
  found at the end costs the whole gate again" is no longer true. Lint and deps come
  first, and the gate stops there, or at its first failed build; `-k` goes on. The advice
  to run `gate NAME --only lint` after a first commit still saves the deps step.
- The same file says "After a gate fails, fix and rerun only the failed steps, then the
  whole gate once". A gate that stopped names the steps it did not run: those count as
  failed too.
- The cost paragraph of that file ("compares the largest changed symbols' callees") can
  name `footprint.py diff --symbols --disasm REGEX`.

## 8. Recommendations

- agent: the three lines above.
- script: `commit_checks.py` names tests that mention a changed tool (filed as E60).
- code: `check.py`'s test runner in a file of its own.
- skill: `measure` can point at `--disasm` where it says to read the disassembly.

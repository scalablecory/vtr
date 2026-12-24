# Self-review: throw-trace's guide, and vtr in a project outside this tree

## 1. Header

2026-12-24. Phase 12l, batch 2: the pilot `throw-trace` (branch `usage-core-2`, merged as
abd88c761) and the consumer build with the page "In your own program" (branch
`consumer-build`, merged as 77a1804d8). The lead's notes: the first merge also fixed
dhcp's CMake files for windows-clang, which was not this branch's doing; the second had no
conflict and no fix, and whole builds, 177 footprint gates a compiler and two images' boots
passed after it.

## 2. Process

- The consumer test should have come before the first guide of the phase, not after some
  fifty. The fresh reader of `throw-trace` was the first to ask how a program gets vtr, and
  the answer was that no program outside the tree that takes memory linked. Every earlier
  guide had said "Link `vtr::x`", and nobody had tried it outside the tree.
- I tested the pilot's code on my own examples: one exception, one thread, a dynamic
  program with its symbols. The sceptical reader ran `throw 42`, an unjoined thread, a
  plugin, a stripped program, no file descriptor left, and a throw in a child of `fork()`.
  Five of those six went wrong, one of them in the library. The list of what a handler for
  uncaught exceptions meets is short and general, and I could have written it myself.
- The test that failed first was worth its hour for the consumer build. It gave three
  different failures for three ways, where I had expected one.

## 3. Inefficiency

- `deps` stops a gate before its tests. dhcp's failure on main cost a second gate with
  `--only`, and that one a third, since I passed two step names that do not exist.
- `footprint.py diff` without `--symbols`, `check.py test` with name prefixes, and a list
  of tests cut from `ctest -N` that held the line "Total Tests: 182" each failed after a
  long job before it in the same command. Each cost one more round in the background.
- `mutate.py --only new` selected nothing in three specs, because I had committed their
  entries as work in progress. It exits 0 with "0 of 0 killed", which reads like a pass.

## 4. Rework

- The handler of the uncaught case, written twice. The first ended with `_Exit(1)` so that
  the test had a tidy exit status: the test's convenience decided what readers copy. A
  `DRIVER` script takes the status, so the program could be right.
- `print_trace` found the program's start by `__ehdr_start`, which in a shared library is
  the library's. I had described the danger in the guide and not removed it.
- `throw-trace-linux`'s README lost two checked lines to `rewrap.py`, which joined them,
  and the gate's release step found it. The skill already says to end them with a full
  stop. The first line ended with a test's name, and the second had one.
- Two mutants of the consumer test survived: one because the script it calls also runs
  through its `#!` line, one because an object library's objects reach nobody. I had
  guessed both failures and not traced them.
- `vtr_trace_names` failed in a project that only adds directories. I found it by asking
  what scope each function runs in, after the page was written, not from the test.

## 5. The work product

- The table of traces without a lock is simpler than what it replaced, and faster when 32
  threads throw. It loses a few more traces then (about one in six, one in eight before).
- `vtr.cmake` still keeps most of what it knows in directory variables, so `vtr_require`
  does not work after `add_subdirectory` alone. Global properties would make every way
  the same. Not worth doing until someone mixes the two.
- A program's own page source in a library that comes later on the link line loses without
  a message. The property is documented, but nothing can warn.
- The consumer test covers `coro` and `pools`. A library with a system part of its own
  (`uring`, `random-linux`) is covered only by `package_test.py`, at the last line.

## 6. Scripts and tools

- `mutate.py` with a selection of nothing should exit with 2, or say "nothing ran" as its
  last line.
- `check.py test --label footprint -p P` would replace the list that I cut from ctest.
- `usage.py sync` now writes a line into every guide: a sweep over 54 files that took one
  second and needed no edit by hand. The next sentence that all guides need goes there.

## 7. Instructions

- "`tools/ci.sh deps` once (every gate runs it)": the gate stops at a `deps` failure that
  is main's. The brief does not say that `--keep-going` runs the rest.
- The usage-guide skill asks for a program for each piece of advice. It does not ask for
  the code to run outside the tree, which is where every reader is.

## 8. Recommendations

- skill (usage-guide): a handler, callback or loop that people copy is run on the ways its
  program can end, not only on the example's own.
- skill (usage-guide): the newcomer's program is built as a consumer
  (`tests/consumer/include/`), not with `tools/probe.py`.
- script: `mutate.py` fails, or says so last, when it selected no entry.
- script: `check.py test` takes a ctest label.
- agent: `gate --keep-going` when `deps` fails on files that the branch did not touch.
- agent: a command in the background holds one job; what follows it is a second one, whose
  arguments were tried first on something small.

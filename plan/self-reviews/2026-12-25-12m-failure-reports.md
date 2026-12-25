# Self-review: what a program says when it fails (decision 0257)

- **Date:** 2026-12-25. **Plan item:** phase 12m, throw-trace, coro's exceptions, unwind
  and cxxabi; decision 0257, items 1 to 20.
- **Branch:** `worktree-agent-a4e3b10c84b0f6fa5`; parts one and two merged as 31a54a85f
  and on main as 827fd8ed0. The follow-ups (item 20, the throw's cost) come after it.
- **The lead's notes:** the intent review said "serves". The lead mended two stale
  sentences in the showcase, a comment in `error_page.cpp` and a note in phase 12g. The
  round over eight presets found `coro_exceptions_detached_qemu` failing in another
  worktree: `symbolize.py` printed the path of the checkout that ccache's object came
  from.

## Process

- The design came first, with target examples and measured probes, and most of it was
  built as written. What changed was what no probe had touched: the capture for a static
  library was tried in 12 combinations and dropped, and two settings for the slots went
  once exceptions could come from memory.
- The follow-up began with code instead of a number to compare with. "Under about 300
  bytes" was known, and the first form cost 1,443. Three forms later it was 277. To list
  what the image links already (its `print`, `__do_catch`) would have led to the last form
  at once.
- **I wrote "an image that never throws pays nothing" before I had measured one.** The
  first check was `boot_smoke`, which gave +0 because it links nothing that I had changed;
  the worker brief warns of exactly that. The next image, `clock_contract`, had grown by
  1,718 bytes. By then the sentence was committed and a gate had started. The reason was
  not visible in the source: Clang's `noexcept` handling links `abi.cpp`'s object into
  images without a throw.
- Nobody measured item 18's cost for each throw until the lead asked for the benchmark.
  `insn.py` needs no quiet machine and says it in 20 seconds. It showed 28 instructions
  more, and three small edits took away 32.

## Inefficiency

- The gate ran twice for the follow-ups; the first was stopped after some minutes, for the
  reason above.
- 28 mutation entries of one file took longer than the three minutes of a foreground call,
  and nothing could be edited in the tests meanwhile. The new entry's survivor, known at
  the start, had to wait for them.
- In part two each footprint question was asked by itself, for one image and one preset.
  `footprint.py diff` takes several of both and keeps its base.

## Rework

- `unwind_check.py` refused four new assembly labels, and `kernel.ld` had put a data
  symbol into `.text`. Both came to light in the closing run over all presets, and only
  because I read its log: my script ended with status 0 although it held `[FAIL]` lines.
  Cause: a chain of commands that reported the last one's status.
- `coro_exceptions_detached_qemu` expects paths from the root, and passes in the worktree
  that compiled the objects. I never ran it over objects of another checkout. Cause: a
  test that reads debug information and a compiler cache that is shared.
- Does `print(e)` have the same fault at run time? No. Its table holds a file's name
  without the directory (`tools/image-builder/trace_names.py`, `os.path.basename`), so no
  build directory is in any line, in this repository or outside. The debug information of
  the program holds such paths, as with every compiler.
- The new footprint test had a condition on the compiler, which `ci.sh deps` cannot
  evaluate when it compares the tests of the CMake files with ctest's. Changed to the
  processor.
- Two unwind rules for saved registers were redundant. Mutants that survived showed it,
  and the rules went instead of getting tests.
- Two older mutation entries of cxxabi had stopped building after an earlier change of
  mine.

## The work product

- The slots' code is simpler than before item 18 and one exception costs four instructions
  less. That a slot's room for the object was cleared for each throw was older and had no
  reason.
- Three platforms hold the same six lines that call `vtr_print_exception`, each marked as
  mirrored. A fourth board with a console needs them too. A shared `terminate.hpp` for the
  platforms would be better; not worth a batch of its own.
- The type is printed as the compiler spells it inside (`St13runtime_error`). It is the
  one place in this work where a reader has to know something. The better text costs 187
  bytes more, and the size limit decided.
- Found and left open: a foreign exception caught again inside its own handler is never
  deleted (12m). The mutant of a line that I had only moved showed it.

## Scripts and tools

- `footprint.py diff` could say when an image does not link any object that changed: "+0,
  and none of the changed files is in this image". The map file, or the archive members in
  the debug information, has the answer. It would have saved the wrong sentence, its
  commit and the stopped gate.
- `insn.py --by-function` prints the functions of the new program only, also with a base.
  To see where the 28 instructions were I built the old program apart and compared two
  lists by eye. `--by-function K` with `--base` should print both columns.
- `check.py build --at REV --out DIR` refuses a directory inside `build/`, where a
  worker's scratch files belong, so the old program went to `/tmp`.

## Instructions

- `vtr-worker.md`: "Measure an image that links the changed code (`nm` it first): a +0 on
  one that does not proves nothing." It is right and I did not follow it. It stands in the
  middle of a paragraph of some thirty lines on cost. A check in the tool would hold
  better than the sentence.
- `vtr-worker.md` asks for the cost of a program that does not opt in. For the language
  runtime there are two of these, one that never throws and one that throws and never
  prints, and I had only the second in mind.

## Recommendations

- script: `footprint.py diff` says when none of the changed files is linked.
- script: `insn.py --by-function` with a base prints both.
- script: `check.py build --at` accepts a directory under `build/scratch/`.
- rule (`tests.md`): a test that reads paths from debug information is run once over
  objects that another worktree compiled, or compares only what does not depend on the
  checkout.
- agent: a change to a hot path of the runtime runs `insn.py --base-rev` at its first
  build, and does not wait for a quiet window.
- code: one shared `std::terminate` for the platforms, with the next board that has a
  console.

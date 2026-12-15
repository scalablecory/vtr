# Self-review: 13j T4, Linux capture by interposition

- Date: 2026-12-14
- Task: phase 13j's T4 (decision 0107 item 7): on Linux, trace libstdc++.so's own throws
  by ELF interposition instead of `--wrap` with `-static-libstdc++`.
- Branch: `worktree-agent-a5483d5f8f65937c9`; merged as 1c076c39.
- The lead's merge notes: no conflicts. After the merge, `decisions.py check` reported
  two problems that came from main's font work (0108's Governs line), and the lead fixed
  them (90916cfd). The lead accepted aborting when no runtime definition exists.

## Process

- The order that worked was a scratch prototype first. I built three files (a fake wrap,
  the interposer, and a main with a static-init throw, `vector::at` and `bad_alloc`) on
  eight compiler, linker and sanitizer combinations. It took about a minute and settled
  the design (`--defsym=__cxa_throw=__wrap___cxa_throw`, with `capture.cpp` untouched)
  before any tree code. That is why images stayed per-symbol identical with no effort.
- What I would do differently: run `check_deps`'s include allow-list, or just grep its
  `STD_HEADERS`, before planning where the code goes. I designed the interposer as an
  object in throw-trace before I found that `<dlfcn.h>` is not allowed in `libraries/`.
  That moved the work into a new hal component (README, CHANGELOG, example, benchmark,
  registry rows). It was the right home, but it was a surprise halfway through planning.
- I tested early: one `check.py test` of the three throw-trace tests on linux-gcc ran
  before any documentation was written, then clang, asan and tsan.

## Inefficiency

- About 15 minutes of reasoning went into a fallback that "throws without a trace" before
  I convinced myself none can exist. The brief asked for one, and the question was
  whether the brief was wrong. A one-paragraph note to the lead early on would have cost
  less.
- My first clang/asan `check.py test` named `throw_trace_linux_example` instead of
  `throw_trace_linux_example_runs`, so both presets were reconfigured for nothing (about
  40 s). `check.py` did suggest the right name.
- Measuring "before": `footprint.py diff --base main` builds main in a worktree, then
  removes it. It prints symbol totals, not `llvm-size` text, so I had to add a main
  worktree by hand to get the text sizes the plan item asked for.
- `ci.sh build-test linux-gcc` took 1028 s, the biggest single cost. It was required by
  the brief.

## Rework

- One mutation entry (the self guard) was INVALID: deleting `self`'s only use tripped
  `-Werror`. `tests.md` says to write `(void)name;`, and I had not applied it. Costs: one
  rerun with `--only`.
- The gate failed `check_release`'s test-files rule because the test was named
  `tests/linux_test.cpp`, copied from topology-linux's pattern. That exemplar predates
  the rule (it is held by the ratchet). Costs: a rename, a commit and a second gate run
  (about 3 minutes).
- The linux-clang hello_web failure looked like my regression until I reproduced it on a
  clean main tree. That took a second worktree and a temporary print edit in it, because
  the test log does not show the page.

## The work product

- `throw-trace-linux` is about 100 lines of code plus the obligatory example and
  benchmark. The example duplicates the test's `vector::at` scenario, so it is small but
  of little extra value. The release check requires it.
- The `--defsym` design means Linux reuses the `__wrap_` and `__real_` names without any
  `--wrap`. That is a little confusing to read, but it kept `capture.cpp` and the images
  byte-identical, and it kept `throw_trace_needs_capture` unchanged. I would keep it.
- `vtr_require(throw-trace-linux)` from a portable component's CMake (only in the hosted
  branch of the capture target) is an edge that the deps manifest does not see. It is
  correct, because it is a link option and not a DEPS entry, but a reader may find it
  surprising. A comment says why.
- The ASan interceptor forwarding is an expected survivor. It is a defensive line I
  believe is right but cannot test.

## Scripts and tools

- `footprint.py diff --base REV` could also print `llvm-size` text, data and bss for
  both builds. That would have saved the hand-made main worktree and two builds.
  Proposal: a `--sizes` flag that prints one line per side.
- A test that renders a page (the hello_web twin, `hello_linux_test.py`) should print
  the page body on failure. `hello_linux_test.py` does; the C++ twin does not, so a
  failure there needs a debug edit. Proposal: the twin's failing CHECK prints `text`.

## Instructions

- The brief said "the outcome must be a correct throw with no trace" for dlsym failing,
  but no such outcome exists, as explained above. Briefs about ABI-level fallbacks should
  ask for "a defined outcome (a throw or a message and abort), never recursion".
- `.claude/skills/new-library/SKILL.md` step 1 does not say that a portable component's
  source may include only the standard library and `vtr/` headers. That was the fact
  that decided the layout here.

## Recommendations

- skill (new-library): in step 1, say that `<dlfcn.h>`, `<unistd.h>` and any other
  non-standard header put the code in `hal/`; check `check_deps.py`'s `STD_HEADERS`.
- script (footprint.py): `diff --base` prints the text, data and bss of both builds.
- code (hello-web twin): print the response text when a page check fails.
- prompt: phrase fallback requirements as "defined outcome, never recursion" rather than
  prescribing an outcome that may not exist.

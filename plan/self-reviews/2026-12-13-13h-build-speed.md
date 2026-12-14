# Self-review: 13h build and test time (F1, F2, F4, F5, F7, F9)

- Date: 2026-12-13
- Task: phase 13h, "Build and test time", items F1, F2, F4, F5, F7 and F9
  (`plan/phase-13h-workability.md`), from `research/build-and-test-time.md`.
- Branch: `worktree-agent-a3e367db5374fab56`, last work commit `980c04eb`; merged into
  main as a fast-forward.
- Lead's merge notes: a fast-forward. `decisions.py`, `docs_check` and `source_lint`
  pass. The lead reconfigures and builds linux-gcc, linux-clang, kvm-x86_64 and
  qemu-aarch64-kernel on main, the full-tree check this branch could not run. The
  `ccache.conf` line goes to the owner.

## Process

The order was right for the code. F1 first, because every later measurement depends on
gcc being cacheable. Then F5, because each reconfigure afterwards cost 8 s instead of
90 s. Then F2, F4, F7. Reading the research document first paid off: every number I
needed for "before" was already there, and the commands that produced them were named.

What I would do differently:

- **Ask for the full-build slot as soon as F4 was written.** I ran a home-made
  `-fsyntax-only` sweep of 240 dependent units at `-j2` for about ten minutes. Then the
  lead freed a slot, and I stopped the sweep half-done. The full linux-gcc build that
  replaced it found the one real fallout (`hid_test.cpp` and `<string>`) in 840 s. The
  sweep bought nothing. The `-j2` limit made it look cheaper than a build, but it was
  the same work without the cache write.
- **Plan the full builds as one budget.** The lead allowed one full-tree build. I spent
  it on linux-gcc, which was right: it fed F1's hit rate, F4's check and F7's link
  numbers together. Then I asked the permission system for kvm-x86_64 and linux-clang
  full builds, and it refused them. I should have asked the lead in my report or by
  message which presets the one build should cover, instead of discovering the limit by
  refusal.
- **Do the item measurements inside the full build.** F7's before and after came from
  relinking the built tree three times (BFD, LLD, LLD), about 45 s of build. That
  worked only because the full tree already existed. Planned from the start, the BFD
  numbers could have come from the full build itself.

## Inefficiency

Where time went (about 67 minutes and 366 tool calls):

- **F5 was the most expensive item in calls, about 100 of the 366.** The work is a
  one-line deletion in 26 files. The worktree rule (Read before Edit) and the shell-edit
  hook (no `sed -i`) make each deletion a Read and an Edit, in batches of eight. It was
  mechanical, but most of the session's calls went to it. A move or a deletion that
  repeats across many files has no cheap path today (see Scripts).
- **F4's verification was the most expensive in wall time, about 25 minutes:** the
  abandoned syntax sweep (about 10 minutes at `-j2`), the 840 s full build, and the
  wait before it. The fix it found was one `#include <string>`.
- **F2 cost the most thought.** It was the only item with a side effect outside its
  plan text (label anchoring, below). It needed three mechanisms: labels, the
  `CTestTestfile.cmake` fallback, and the anchored regexes in five files. Then two test
  files, a new oracle script, and ten mutations, five of which reconfigure linux-gcc
  (49 s for the spec).
- **The background waits were idle time.** For the long jobs (configures of main's
  trees, the sweep, ctest) I ended turns to wait for notifications, and that worked.
  But I first tried a `sleep 0` placeholder, and I wrote two waiter jobs that were not
  needed.
- **Hook refusals:** two. Inline Python that wrote into the scratchpad was refused
  because the hook cannot resolve `$S` in a redirect target. I rewrote the commands
  with literal paths, then as a script file. Cheap, but avoidable with the rule "spell
  scratch paths out in redirects".

## Rework

- **The `ctest_file_command` regex.** I wrote it for `add_test([=[name]=] ...)`, the form
  ctest uses in some places. CMake 4.5's `CTestTestfile.cmake` writes
  `add_test("name" "path" ...)`. The first real run returned `[]`. Cause: an assumption
  about the file format, not a read of it. One `grep` of the real file before writing
  the regex would have saved the round.
- **The heavy-include check matched nothing at first.** I checked `src.code_lines` to
  skip comments, but `cxx.Source` blanks preprocessor lines in its code view. Three
  tests failed until the check used `comment_spans` instead. Cause: I used a helper
  without reading what it blanks.
- **Conflict markers in the merge commit.** `git merge` reported two conflicted
  CHANGELOGs, and I read only the `tail -5` of its output, which named one. The
  `no_conflict_markers` hook caught the second before the commit. Cause: filtering a
  command's output to its tail, which the agent file warns against for checks; it
  applies to `git merge` too.
- **The F4 fallout.** `hid_test.cpp` used `std::string` through `frame.hpp`'s
  `<memory>`. My grep scan before the build looked for the facilities of `<memory>`,
  `<ostream>`, `<format>`, `<chrono>` and `<sstream>`, but not for what `<format>` pulls
  in transitively (`<string>`, `<optional>`, `<array>`...). The full build found it. A
  scan cannot replace that build. The kvm-x86_64 and linux-clang trees were not built
  after F4, so the lead's post-merge builds may find more of the same.

### The label anchoring: how I found it, and how the next one is caught

I found it by asking, before committing the labels, who reads labels. `git grep` for
`-L`, `-LE` and `LABELS` in `tools/`, `.github/` and the scripts gave the list. ctest
matches each label against an unanchored regex, so `build-target:core_example` matches
`-LE example`. I then measured it from the configured tree's ctest JSON. The tiers'
selections, applied with and without the new labels, differed by 94 tests on
linux-aarch64's selection and by none on the others.

Nothing in the plan item pointed at this. It was found because I asked who consumed the
thing I changed. That is not a rule anywhere.

How a future change is caught:

- `tools/tests/test_ci_labels.py` checks that every selection in `run.py`'s PRESETS
  matches its own words whole, and does not match `build-target:<word>`. It runs in
  `ci.sh deps`.
- It does not cover the selections written out in `tools/ci.sh`, the gate's in
  `check.py`, `coverage.py` or the GitHub workflows. Those are anchored now, but a new
  unanchored `-LE x` in any of them would pass every check.
- It does not cover a new label whose name is a substring of another label.

The general catch would be a `source_lint`-style scan of every `-L`/`-LE` argument in
the tree's scripts and workflows, refusing a regex that is not `^(...)$`. That is a
recommendation below, not done.

## The work product

- **F2 has two mechanisms where one might do.** With the `CTestTestfile.cmake` fallback,
  the helpers' labels are redundant for `check.py test`. The fallback finds every
  test's executable, labelled or not. I kept the labels because you preferred them, and
  because tools that read ctest's JSON (F11, `ci/run.py inner`) can use them without
  parsing CMake's output. But the labels are the reason the anchoring exists. Had I
  chosen the fallback alone, F2 would have touched one file and needed no anchoring.
  Worth deciding before F3 adds labels to the script tests. If labels stay, F3 should
  also make `ci/run.py inner` use them in place of its own "build every executable in
  the directory" fallback.
- **The `find-python` and `heavy-include` lint checks are right as lint.** They run on
  every edit and cost nothing. `find-python` has no backlog, so it is effectively a
  hard rule.
- **`detail::owned_object` in `devices.hpp`** is a small hand-written type-erased
  owner. It is 25 lines in a public header, but it is test infrastructure and replaced
  a `shared_ptr<void>`, so I would not move it.
- **`tools/tests/build_target_labels.py`** lives in `tools/tests/` because it is a
  mutation oracle. With `--unlabelled` it is also the F3 worklist, and arguably belongs
  in `check.py list` or `ci.sh status`. Leave it for F3 to decide.
- **The `.claude/rules` text** for anchoring and for Python is in `cmake.md`, and for
  heavy headers in `headers.md`. They load where the mistakes are made.

### The llvm-mos `ld.lld` trap

GCC's `-fuse-ld=lld` takes `ld.lld` from `PATH`, and on this machine that is
`~/.local/opt/llvm-mos/bin/ld.lld` (LLD 24, a 6502 fork). Clang takes its own. I found
it by checking `which -a ld.lld` before choosing the flag, because CLAUDE.md warns about
llvm-mos shadowing `clang`. The same shadowing applies to every LLVM tool name.

Should something refuse a non-20 lld? Yes, at configure time, not in `check.py`:

- The configure is where the linker is chosen, and it runs for every caller: `check.py`,
  `ci.sh`, a bare `cmake --preset`, the standalone builds.
- A check in `cmake/vtr.cmake` would cost one `execute_process` per configure, under a
  second. When `CMAKE_LINKER_TYPE` is `LLD`, it would link a probe with
  `-Wl,--version`, or run the resolved linker's `--version`, and fail if the version is
  not 20.
- The `-B/usr/lib/llvm-20/bin/` in linux-gcc fixes it today. But nothing stops the next
  preset, or a toolchain file, from adding `-fuse-ld=lld` to a gcc build and silently
  linking with llvm-mos. Such a build could work for months; the fork is close enough
  to LLD to link x86-64.
- `check.py` refusing it would miss every path that does not go through `check.py`.

## Scripts and tools

Run more than once, or filtered by hand:

- **`links.py BUILD`** (scratchpad), run four times: the sum, median and largest of the
  latest link durations in `.ninja_log`. Proposal: `tools/measure/ninja_times.py BUILD
  [--rule link|compile|scan] [--since TIMESTAMP]`, printing one line per rule. It
  answers "what did this build spend on X" for F6, F8 and F11 too. Output: three lines.
- **`hdr.sh ROOT HEADER`** (scratchpad), run seven times: which heavy standard headers a
  header reaches, and its `-fsyntax-only` time, with every `include/` on the path.
  Proposal: `tools/probe.py --header vtr/coro/frame.hpp --cost`, printing the
  preprocessed line count, the heavy headers reached and the user time over three runs.
  The research and F4's evidence were both this measurement.
- **`dependents.py`** (scratchpad): the translation units that reach a header, from
  `compile_commands.json` and a textual include scan. F11 needs the same thing from
  `.ninja_deps`, more exactly. Proposal: `ninja_dependents.py BUILD HEADER`, printing
  the count and the targets.
- **`ccache` evidence.** `CCACHE_LOGFILE` and `CCACHE_STATSLOG` set per command,
  `ccache --show-log-stats` filtered by hand. Proposal: `check.py build --cache-stats`,
  which sets a stats log for that build and prints its hit line, so "show the hit rate"
  is one flag.
- **A one-line deletion in many files** took about 100 calls. Proposal: a mode of the
  shell-edit hook's allowlist, or a `tools/edit/delete_line.py PATTERN FILE...` that is
  allowed because it refuses anything but deleting exactly-matching whole lines and
  prints the diff. It would be honest about what it changes, which is the hook's
  purpose.

Where existing tools misled or lacked a mode:

- **`check.py build` has no `-j`.** I used `CMAKE_BUILD_PARALLEL_LEVEL=2`, which `cmake
  --build` honours. But `ci.sh inner` calls raw `ninja` without `-j`, so the `-j2`
  limit of the brief could not be kept through it. I prebuilt with `check.py build`
  first, so its ninja found nothing to do. `check.py build -j N`, and `ci.sh inner`
  honouring the same variable, would make the brief's limits enforceable.
- **`mutate.py` specs with a `timeout` key.** I added one and did not check whether it
  is read. It is harmless, but the spec format's keys are not validated.

## Instructions

- The brief said "Prefer having the `vtr_test`/... functions add a `build-target:`
  label, so ctest's metadata names the target before it exists". That was correct, but
  it did not say that labels are matched by unanchored regexes. Neither did
  `.claude/rules/cmake.md` ("Test labels") or `cmake/README.md`'s label table. Fixed in
  this branch: both now say to select by whole label.
- The agent file's "Never filter a check's output to its last lines" names checks. I
  applied `tail -5` to `git merge` and missed a conflict. Suggest: "never tail a
  command whose failures you act on: checks, merges, builds".
- "Up to two build-heavy agents ... Build and test only what you touch" fits a leaf
  library. It does not fit an item whose evidence is a full-tree number (F1's hit
  rate). The brief handled it by granting one full build when a slot freed. The agent
  file could say: an item that changes every tree (presets, `vtr.cmake`, a core header)
  asks the lead up front for the full builds its evidence needs, naming the presets.
- CLAUDE.md's toolchain warning names `clang`, `clang++`, `clang-tidy`, `clang-format`
  and `clangd`. It does not name `ld.lld` and `lld`, which are shadowed the same way and
  bit here. Add them.

## Recommendations

1. **code:** a configure check in `cmake/vtr.cmake` that fails when a hosted build
   resolves `ld.lld` to anything but LLD 20.
2. **script:** a lint over the tree's scripts and workflows that refuses an unanchored
   ctest `-L`/`-LE` regex; `test_ci_labels.py` covers only `run.py`.
3. **CLAUDE.md:** add `ld.lld` and `lld` to the llvm-mos shadowing warning.
4. **script:** `check.py build -j N`, and `ci.sh inner` honouring
   `CMAKE_BUILD_PARALLEL_LEVEL`, so a brief's `-j2` can be kept.
5. **script:** `tools/measure/ninja_times.py` (link, compile and scan sums from
   `.ninja_log`) and `probe.py --header H --cost`.
6. **agent:** "never tail a command whose failures you act on (checks, merges, builds)".
7. **agent and prompt:** an item that changes every tree asks the lead up front for the
   full builds its evidence needs, naming the presets.
8. **plan (F3):** decide whether build-target labels stay, given the
   `CTestTestfile.cmake` fallback finds every binary test's target. If they stay, make
   `ci/run.py inner` use them.
9. **script:** an allowed narrow tool for deleting the same exact line from many files,
   printing its diff.

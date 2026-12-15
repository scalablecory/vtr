# Self-review: throw-trace's capture moved from `vtr::raise` to `__cxa_throw`

## Header

- Date: 2026-12-14
- Task: remove the weak hook from `vtr::raise`; capture every throw with a link-time
  `--wrap=__cxa_throw` only in programs that opt in; `find` by the thrown object's
  address; rethrow semantics; `/fail/plain` traced
- Plan item: plan/phase-12d-application-libraries.md, the hello-web error-handler split:
  "strict pay-for-use" and "a throw that bypasses `vtr::raise`"
- Branch: worktree-agent-a957f31f24ae607d5
- Merge: dd0c7563, a fast-forward
- Lead's notes: decisions, docs_check, source_lint, deps and compliance pass after the
  merge. `--no-larger` was accepted over a per-preset `--max-text` number.

## Process

What went well was the order of the first hour.
- I read the brief and listed the hook's callers with one grep.
- I reverted `failure.hpp` from `git show 083a19fb^` instead of editing it by hand.
- Before writing any library code, I ran a scratch program through `--wrap` with
  `-static-libstdc++` on four compiler and sanitizer setups. That settled the riskiest
  question, ASan's and TSan's own `__cxa_throw` interceptors, in about two minutes.
- The same experiment showed something the brief did not anticipate: libstdc++.so's
  internal throws (`vector::at`) bypass `--wrap`. It also showed the stale-record case:
  `make_exception_ptr` reused the address of a freed exception.

What I would do differently:

- **Run check_release's naming rule at the first build.** I named the new test files
  `tests/needs_capture.cpp` and `tests/raise_probe.cpp`. Both failed the gate's
  `test-files` check (`tests/<component>_<topic>.cpp`) on the first gate run, after the
  mutations had run. The rename then touched the CMake files and the READMEs.
  `source_lint.py` at the first build does not check this; only `check_release` does.
- **Use a footprint test's output as a target name from the start.** Two of my new tests
  pass a library or object file on their command line (a link probe's archive, a
  footprint gate's `.o`). `check.py gate` took that path's basename as the target to
  build, and failed with `unknown target 'libvtr_throw_trace'`. I fixed `check.py` (the
  gate now skips `.a`, `.o` and `.obj` and falls back to the build-target label). A
  check of how the gate resolves a test's target, made when I wrote the test, would
  have found this an hour earlier.
- **Measure the merge base early, in the background.** I built the merge base from
  `git archive` in the scratchpad while I wrote docs. That worked well. I should have
  started it right after the scratch experiment, so the Evidence numbers were ready
  when I first wrote the decision text.

## Inefficiency

- **The 17-minute full linux-clang build.** I meant to look at `std_route`'s address in
  `web_error_test` on clang. I ran `tools/check.py build -p linux-clang`, followed by
  `llvm-nm`, as one command. Without a target, `check.py build` builds the whole tree:
  1063.7 s, at medium load, while another worker was building.
  - What made it easy:
    - `check.py build [-p PRESET] [-k]` is listed in CLAUDE.md beside `check.py test`, and
      it looks like the cheap form.
    - Its usage gives no hint that an empty target list means the whole tree.
    - The preset's build directory already existed (`web_error_test` had been built by
      the gate), so I expected an incremental no-op. But the gate builds only the
      component's targets, and the rest of the linux-clang tree had never been built in
      this worktree.
    - The harness moved the command to the background after a few minutes, so the
      cost showed only when it finished.
  - What would prevent it:
    - `check.py build` without a target refuses unless given `--all`, and prints
      "name a target (check.py build -p P TARGET) or pass --all".
    - Or it estimates the dirty work first (`ninja -n | wc -l`) and refuses above a
      threshold without `--all`.
    - What I needed was `check.py build -p linux-clang web_error_test`: 55 s, which is
      what I ran next.
- **Mutations rerun three times.**
  - The first run had one invalid entry: a `to` that left a variable unused under
    `-Werror`. The tests rule says to write `&& false`, and I didn't.
  - One survivor came from the link-probe test linking without `--gc-sections`: the
    unreferenced wraps kept the `__real_` reference alive whatever `find` did.
  - Two survivors came from the duplicate GCC manglings in nm. Both `raise` and its copy
    were listed twice, so a +1 byte change still fitted under twice the reference.
  - `--spec ... --check --compile` would have caught the invalid entry, about 2 minutes
    earlier. The other three needed real runs.
- **Two merges of main, each with conflicts in the same four tools files.** The tools
  batches landed while I worked. I resolved them with `mutate.py --union` and by hand.
  It took about 10 minutes in all, and the unit tests and specs had to be rerun after
  each merge.

## Rework

- **`web_error_test` failed on linux-clang only.** Its `test_symbols` named a frame by
  the first function within 256 bytes of it. On clang `std_route` lies 0x60 bytes after
  `raise_route`, so the frame was named `raise_route`.
  - Cause: a test helper written for one named function, then extended by me to two
    without thinking about layout. I tested on linux-gcc only before the gate.
  - Fix: take the nearest function start below the frame.
- **QEMU's `/fail/plain` check looked for `exception: oops`.** The image prints `4oops`:
  `no_symbols` does not demangle type names.
  - Cause: I assumed from the twin's output. The page in an image was already that way.
  - Fix: match what() instead.
- **The two test files renamed, and `check.py`'s gate fixed.** See Process; the cause
  was a rule I did not check before the first gate.
- **The lead made no fixes after the merge.**

## The work product

- **The opt-in target, `vtr::throw-trace-capture`.** It is an extra CMake target in a
  component, the only one in the tree, and nothing checks it. An application must
  remember `TRACES` as well as passing `web::error_page`.
  - The link-failure anchor (`wrapped_allocation`) makes forgetting it loud. But the
    message (`undefined symbol: __real___cxa_allocate_exception`) does not say what to
    do. The comment at the definition does, and the README.
  - Better, perhaps: `web::error_page` could live in a header that a web app includes
    only with `TRACES`, so the include path itself carries the opt-in. Not worth doing
    before (b) and (c) reshape the page.
- **`-static-libstdc++` for hosted opt-in programs.** It is the only way I found to
  reach libstdc++.so's internal throws without an OS API, and it costs +225 KB in
  hello_web on Linux.
  - The alternative is interposing `__cxa_throw` with `dlsym(RTLD_NEXT)` in the Linux
    host (platforms/web-host). That would avoid the static link, but split the capture
    between a portable and a hosted part.
  - Worth revisiting only if a second hosted program opts in.
- **`find`'s anchor.** A `const volatile` function pointer read on every call is a
  trick. A cleaner way would be a linker option such as `-Wl,--require-defined`, but it
  would have to go on every program that links web, which is the problem the separate
  target avoids. I'd leave it.
- **`core_raise_footprint` compares against a copy of `raise`'s body in the probe.** A
  deliberate change to `raise` must change the copy too; the probe's comment says so.
  It is the right shape (accepted by the lead).
- **The allocation wrap.** It clears matching records with no claim on the slot, so two
  cores could race on one slot. This is the same hazard the README already lists for
  more than `slots` throws in flight. Acceptable for single core first.
- **File sizes are small and well under their limits.** `capture.cpp` is about 140
  lines.

## Scripts and tools

- **I compiled the probe against another header three times by hand.** The first try
  was an inline Python that the shell-edit hook refused, though it wrote only to the
  scratchpad: the hook's pattern match saw a repository path in the source string. I
  then wrote `nopprobe.py` in the scratchpad.
  - Proposal: `tools/probe.py --compile-like TARGET FILE [--include-first DIR] -o OUT`.
    It would recompile one TU with the flags in `compile_commands.json`, with an
    overlay include directory in front, and print the object's path. It would have
    replaced three ad-hoc scripts: measuring `raise` with the hook from the merge
    base's header, testing the nop mutant, and checking the kvm flags.
- **I found the build-test logs by hand.** The QEMU test lines are in
  `build/ci-logs/build-test_<preset>.log`; I first looked in `build/logs/`. ci.sh's
  summary prints `[ok] build-test P (N s)` with no log path when a run passes.
  - Proposal: `tools/ci.sh build-test ... --show TESTREGEX`. After each preset it would
    print the matching tests' verdicts and times in one line each, so a brief's "report
    the times of X, Y, Z on every preset" is one command, not a grep of five logs.
- **`mutate.py --check-spec A,B` fails ("0 entries, 1 problem").** The new `--spec
  A,B,C` comma form is not accepted by `--check-spec`. It should accept the same list
  syntax.
- **`footprint.py diff --symbols --base REV TARGET`** (from the tools batch) arrived
  after I had built the merge base myself in the scratchpad. It would have saved that
  step; next time I'd use it.

## Instructions

- **The brief said `--wrap` belongs on "throw-trace's CMake target ... only into
  targets that link throw-trace".** That was wrong here, since web links throw-trace
  into every web program. A brief that prescribes a mechanism could state the
  invariant it protects ("only programs that ask for traces carry any of it"), so a
  worker departs from the mechanism knowingly.
- **The brief's "Linux (hosted, libstdc++): link `-Wl,--wrap=__cxa_throw`"** did not
  anticipate libstdc++.so's internal throws, although the test it asked for
  (`std::vector::at`) needs them. Briefs that name a mechanism should say "verified" or
  "a guess".
- **The vtr-worker file's "Run `tools/lint/source_lint.py` on every new or moved ...
  file at its first build"** misses check_release's `test-files` rule, which is what
  failed. Adding "and `tools/check-release/check_release.py COMPONENT`" to that line
  would have caught it.
- **CLAUDE.md's `tools/check.py build [-p PRESET] [-k]`** does not say that an empty
  target list means the whole tree. The line invites the 17-minute mistake.

## Recommendations

- **script:** `check.py build` refuses a whole-tree build without `--all`, or above a
  dirty-target threshold.
- **CLAUDE.md:** the build line reads `tools/check.py build -p PRESET TARGET... [-k]
  (--all for the tree)`.
- **agent:** the vtr-worker file's first-build line adds check_release for the
  component (the `test-files` naming rule).
- **prompt:** a brief that prescribes a mechanism names the invariant behind it, and
  marks the mechanism as verified or a guess.
- **script:** `probe.py --compile-like TARGET FILE --include-first DIR`, to recompile
  one TU with the preset's flags against an alternative header.
- **script:** `ci.sh build-test --show REGEX`, per-preset verdicts and times of the
  named tests.
- **script:** `mutate.py --check-spec` accepts the `A,B,C` list form `--spec` takes.
- **rule:** `tests.md` says a test whose command reads a library or object file
  carries a build-target label naming the target to build.
- **code:** throw-trace's link-failure message could be clearer. A tiny undefined
  symbol named for the fix (for example `vtr_link_with_throw_trace_capture`, aliased
  by the wrap's object) would read better than `__real___cxa_allocate_exception`.
  Worth doing when (b) next opens capture.cpp.

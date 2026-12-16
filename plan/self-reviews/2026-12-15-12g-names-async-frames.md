# Self-review: 12g (c) names in an image, (b) async frames in the page

- **Date:** 2026-12-15.
- **Task:** phase 12g (c), names in an image (decision 0107 item 10, 13j's T9), and (b),
  async frames in the page (decision 0107 items 1 to 3, 13j's T1, T2, T6). Then retake
  the screenshots and remeasure the root README's size block.
- **Branch:** `worktree-agent-a059fa2e942792687`, merged as `0bd7bba3`.
- **The lead's merge notes:** no conflicts; plan, docs_check, decisions, indexes, readme
  sources and deps all ok; `readme_image measure --check` matches. The lead is asking the
  owner whether `/fail` becomes a coroutine, which is what (b)'s hello-web part waits on.

## Process

- (c) landed first and (b) second, in separate commits. That order was right: the page
  had to name frames before awaited frames on it meant anything.
- What I would change: read decision 0107's item 3 ("same call with same argument")
  before writing the boundary call, not after the footprint diff. I first wrote a
  two-argument `vtr_coro_keep_exception(header, slot)`. Every coroutine grew by 7-48
  bytes, and the boundary was redone as the one-argument form with `header_of(slot)`.
- I ran `footprint.py diff --symbols` on hello_minimal only after the tests passed, not
  at the first build. Two costs surfaced late:
  - the two-argument call above;
  - `vtr_image_line` built on `platform::format`, which linked a second printf instance
    (2.8 KB).

  The agent file says to diff at the first build. I did not, and the boundary rewrite
  made several mutation entries stale.
- I tested (b) late against the forwarders that pass a type-erased handle: web_host's
  request log and async-io's `legacy_op`. The `static_assert` on `await_suspend` broke
  both (`alignof(void)`). A grep for `await_suspend(std::coroutine_handle<>` callers
  before adding the check would have found them at once.

## Inefficiency

- I built the whole linux-gcc tree once (1,603 steps, 791 s) to find every promise type
  that `task` awaits. A grep for `promise_type` together with `task<` would have given
  the list; the build only confirmed it.
- One build ran while I overwrote `hosted_symbols.hpp` by mistake (a Write without a
  prior Read, which I restored with `git restore`). The build saw the half state and had
  to be rerun.
- The release step of the throw-trace and web gates failed twice, on checks I could have
  run first:
  - test source names: `test-files` wants `throw_trace_<topic>.cpp`;
  - the README's count of web_error_test cases, which went from 10 to 12.

  Each failure cost a gate rerun with `--only`.
- py_lint flagged older long lines in `elf2efi.py` and `hello_qemu_test.py` once I
  touched those files. That cost an extra commit.

## Rework

- **The boundary call (two arguments, then one):** the cause was the missed decision
  text. The rewrite also forced the coro and throw-trace spec entries' `from` text to be
  rewritten.
- **Mutants invalid under -Werror:**
  - an unused variable;
  - a comma in a declaration;
  - web's old #139: `(false && ...)`, which -Wparentheses rejects.

  Each was rewritten to `return {}`, `&& false` or added parentheses. The cause is that
  spec entries are written from prose and not compiled until `mutate.py` runs.
- **Entries went stale:** my new lines duplicated an existing entry's `from` text, so the
  entry no longer matched exactly once. I restructured the code to make it unique again.
- **`attach.hpp` moved from `src/` to `include/.../detail/`:** check-deps refuses quoted
  includes, and I learned that only from `ci.sh deps`.
- **`-fno-exceptions` in two tool tests needed a reason comment:** `ci.sh deps` enforces
  it, and I had not run it early.
- The lead needed no fixes after the merge.

## The work product

- `async_frame` as the first base works without a vtable or per-frame cost. It does make
  the promise layout a contract: alignment at most `2*sizeof(void*)`, and the first base
  comes first. The `static_assert` checks it only through typed handles. The
  type-erased overloads are a hole that a runtime check (a debug-only tag word) could
  close. It is not worth doing now.
- The awaited-frame lookup at `fn_start + 1`, with clone-suffix stripping in
  `error_page.cpp`, is string surgery on compiler naming (`[clone .destroy]`,
  `(.destroy)`). It belongs in `trace_names.py`, so the table holds the coroutine's
  plain name and the page does not strip at all. It is worth doing with (b)'s hello-web
  part.
- `#31` (the when_all child's wrap) is a surviving mutant because the task boundary
  always attaches first. The when_all child's call to the wrap may be removable. That
  needs a case where a when_all child's exception is not first seen by a task boundary,
  and I found none.
- The README size block does not name the table (about 50 KB unexplained). This is
  recorded as a gap under (c); `readme_image.py` should report sections appended by
  `elf2efi`.
- hello_web's footprint was not re-diffed after the printf and boundary fixes. Only the
  README total is current.

## Scripts and tools

- **A footprint check of an opt-in feature from a program that does not opt in:** I
  ran `footprint.py diff --symbols` against main by hand several times, building main's
  image separately. Proposed: `tools/footprint/footprint.py diff-main TARGET -p PRESET`,
  which builds the target at the merge base in a cached tree and prints the top symbol
  deltas. It would have caught both late costs at the first build.
- **The release check's README checks without the whole gate:** a
  `check_release.py COMPONENT --only test-files,readme-counts` run takes seconds and
  would have saved two gate reruns.
- **A list of every `coroutine_handle<>`-typed `await_suspend` and every `promise_type`
  in the tree:** I ran these greps four times with hand filtering. Proposed:
  `tools/check.py list --promises`, which lists the promise types and the type-erased
  awaiters.
- **`check.py test` has no `-k`:** I passed `-k` (from `build`), and it failed. A
  consistent flag set across `build` and `test` would help.

## Instructions

- The agent file's "Run `footprint.py diff --symbols` on a program that does not opt in
  at the first build of the change" is right, and I did not follow it. It could name the
  boundary-call case: a change to a function every coroutine calls is such a change even
  without an option.
- "Every parser ... ships a `vtr_fuzz` target" applied to the name table reader. Nothing
  in the brief said so, but the rule caught it in time.
- The owner's direction "if you finish (c) but not (b), retake only the console GIF" did
  not say what to do with the error-page PNGs the script rewrites anyway. I committed
  them, out of the READMEs. A sentence in the (g) sub-item would remove the doubt.

## Recommendations

- [script] `footprint.py diff-main TARGET`: the main-versus-branch symbol diff in one
  command, for the first build of a change to shared code.
- [script] `check_release.py --only` for the README and test-file checks, runnable
  before a gate.
- [rule] `.claude/rules/tests.md`: a mutant must keep every variable used and compile
  under -Werror on GCC and Clang. Prefer `&& false` and `return {}` forms.
- [code] Move the clone-suffix stripping from `error_page.cpp` into `trace_names.py`.
- [code] Have `readme_image.py` report the sections that `elf2efi` appends (`.vtrn`).
- [prompt] For decision-record work, the brief should quote the decision items that
  constrain an ABI (here item 3, "same call with same argument").

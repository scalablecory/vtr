# Self-review: the GCC co_await operand miscompile (13j, under E7)

- **Date:** 2026-12-14
- **Task:** decide whether the `https_h2_sim` failure of `if (co_await handshake_ended(ts)
  && conn.alpn() == "h2")` under GCC 14 was a GCC bug or a fault in `vtr::task`'s
  awaiter. Then, as a follow-up: a lint check for the rule, and the two
  `http2_adapter_test` loops rewritten.
- **Plan item:** phase 13j, the E7 elision sub-items (a ticked diagnosis note and its two
  children).
- **Branch:** `worktree-agent-acde3356d352f21b8`. The first commit (`30a4aee9`) was merged as
  a fast-forward. The lead's notes: docs_check and source_lint pass. The follow-up commits
  are on the branch.

## Process

The order that found the cause was the right one, but it found it late. My first two
repros (a standalone task, then `vtr::task` with a template callee, a default argument and
try/catch) put scalar or `bool` operands on the right of `&&`. Both passed under every
compiler and flag set, so I went to the real target. I compiled `sim.cpp` alone with main's
`compile_commands.json` flags, linked it against main's `build/linux-gcc` libraries, and
saw the failure in two minutes without building the tree. One debug variant moved
`conn.alpn() == "h2"` into a helper function and passed. That pointed at the right
operand's temporaries, and the standalone repro then failed on its first try. Knowing the
answer, I would have taken the failing expression's exact shape (a class-type operand
after the await) into the first repro, not only the callee's shape. I would also have
gone to the real target first, since it was cheap.

The preset compiles at `-Og`, not the `-O2` that `tools/probe.py` uses. That cost nothing
here because the bug shows at every level, but I found it only by reading
`compile_commands.json`.

For the follow-up I wrote the http2 edit first and started its two test builds in the
background (7 s gcc, 13 s clang plus a 3 s configure). I wrote the lint check while they
ran. The tests found nothing. The first mutation run found two holes in them (an `if`
body after the head, a lambda in a loop condition), and adding the tests closed both.

## Inefficiency

- The bugzilla search took four web calls. gcc.gnu.org and its sourceware mirror refuse
  automated clients (Anubis), so PR 101027's status is still unknown. Next time, one
  search, then stop.
- The first tree scan was an ad-hoc regex over raw lines. It missed multi-line
  statements and two `http_test.cpp` sites. The lint check later found 15 sites against
  the hand list's 13.
- `ci.sh deps` failed on a stale mutation entry: adding `await-operand` after
  `noreturn-nothrow` in `DECL_CHECKS` changed the line that entry's `from` names. I had
  run `mutate.py --spec ... --match await-operand`, which does not check the other
  entries. `mutate.py --check-spec SPEC` (a second) would have caught it before the
  commit.

## Rework

- The comment I first wrote in `sim.cpp` and the plan note had to change once the scope
  grew (the comma and `?:` cases, by-value arguments, loop conditions). Each new form came
  from a new probe, not from the first analysis.
- In `_after_await`, after a `)` I looked up the closed group instead of the one around
  it. Tests passed by accident. I found it while writing mutations, added a test
  (`k((co_await g()), h && i)`), and its mutation now kills.
- The stale `noreturn-nothrow` mutation entry described above.

## The work product

- The check is a text scan with no types, so it flags operands that are only scalars
  (`|| stop.requested()`). The backlog has 15 such sites, all harmless today. I chose
  this over guessing types: the rule is "await into a local", which is simple to state
  and to follow. The cost is a ratchet whose entries are not bugs. The research note
  records each one's reason.
- `source_lint.py` grew by about 240 lines, to about 1080. Python has no size limit there,
  but the file now holds twelve checks. Moving the C++ expression helpers
  (`_group_end`, `_operand_end`, `_opener`, `_kind`) into `cxx.py`, beside the other
  scanners, would keep `source_lint.py` to the checks. Worth doing when the next check
  needs them, not now.
- `_kind` sorts a `{` into a block or an initializer list by the character before it. A
  lambda with a trailing return type (`-> task<> {`) is taken for a list. That only
  matters for an await inside such a lambda inside a loop condition. The tests do not
  cover it.
- The repro in `research/gcc-coawait-operands/` is not built by ctest. Building it would
  show when a GCC upgrade fixes the bug, but a test that asserts a miscompile is odd. I
  left it as research.

## Scripts and tools

- **`tools/probe.py` has no `--flags-of TARGET` mode.** Rebuilding one test's TU with
  that target's flags (from `compile_commands.json`) and its preset's link line (from
  `build.ninja`) took four manual steps and two `python3 -c` scripts. A
  `tools/probe.py --like TARGET FILE.cpp` that compiles FILE in place of TARGET's source,
  links like TARGET and runs it would have saved about ten minutes. It also needs no tree
  build when main's build directory is current.
- `mutate.py --spec --match` could run `--check-spec` on the whole spec first, cheaply,
  so a stale entry elsewhere in the same spec shows before the commit.

## Instructions

- The brief said to search bugzilla. The worker agent file should say that bugzilla and
  sourceware refuse automated fetches, so a search there ends at its first result.
- `.claude/rules/tests.md` says "Write a spec's C++ entries, then run `--spec F --check
  --compile`". For a Python tool's spec, the matching step is `--check-spec`, which the
  rule does not name.

## Recommendations

- script: `tools/probe.py --like TARGET` (compile and link one file as TARGET would).
- script: `mutate.py --spec ... --match` runs `--check-spec` on the whole spec first.
- rule: `tests.md`, "Proving a test": name `--check-spec` for a Python tool's spec after
  any edit to the tool.
- agent: `vtr-worker.md`: GCC bugzilla is not readable by automated clients.
- code: move `source_lint.py`'s expression helpers into `tools/lint/cxx.py` when the next
  check needs them.
- code: rewrite the 15 backlog sites into locals when their files are next opened.

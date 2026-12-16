# Self-review: two compile-time guards (12d WRP-4's order, 12g's silent skip)

- Date: 2026-12-16. Items: phase 12d, WRP-4's "No test guards the order"; phase 12g,
  `host_events`' silent skip of a one-argument UTC setter.
- Branch `worktree-agent-ac564fb80e523691e`, merged as b954fe3b. Lead's notes: merged
  clean, push pending its checks.

## Process

Reading the brief's line numbers against my base found nothing for the 12g item: main
had moved since the worktree was cut. A fast-forward to main first would have saved two
searches. After that the order worked: the plan lines, then the code they name, then a
test, the mutation entry, and only then the next item.

## Inefficiency and rework

- **The `cat > /dev/null` hang.** I began one Bash command with `cat > /dev/null;`, a
  stray leftover from drafting a heredoc that I replaced with `printf`. With no file
  argument `cat` reads standard input, which the tool leaves open and never closes, so it
  blocked. The command went to the background after the 120 s timeout and I stopped it
  with TaskStop. It cost about two minutes and nothing ran twice. The cause is mine: a
  command is not proofread before it runs.
- The formatter reflowed the new `static_assert`s, which made both mutation entries'
  `from` stale. I had written the entries before running `lint --fix --format-only`.
  tests.md already says to format before writing entries, and I didn't. Rework was two
  small edits.
- I briefly looked for the response file under `examples/hello-web/` in the build tree.
  The binary dir is `build/<preset>/vtr/hello-web/`.

## The work product

- WRP-4: the brief asked for a `static_assert`. tests.md's "a concept's refusal is
  tested at run time" applies equally to any compile-time fact a mutant should change,
  so I used a constexpr value checked with `CHECK`. The mutant was killed, not INVALID.
- 12g: the response file built by `file(GENERATE)` from `hello_web_events_sim`'s
  `INCLUDE_DIRECTORIES` avoids the hand-kept include list that cmake.md warns about
  (`log_refused` broke that way). The other `*_refused` tests could adopt it; that isn't
  worth doing until one of them breaks again.
- The mutants (`true || !requires ...`) keep compiling and are killed by the
  compile-fail tests. tests.md says a line guarded only by a compile-fail test gets no
  entry, because its mutants read INVALID. That holds only for mutants that break the
  build. A mutant that weakens the assert builds, and the compile-fail test kills it.

## Recommendations

- rule (tests.md, "Proving a test"): add that a `static_assert` whose condition is
  weakened (`true || ...`) builds, and a compile-fail ctest kills it. Such lines can
  have entries (as `json_fields_refused_*` already do).
- rule (cmake.md): a compile-fail test can take its flags from a target through
  `file(GENERATE)` and a response file (`examples/hello-web/CMakeLists.txt`) instead of
  a hand-kept include list.
- prompt: a brief that cites plan line numbers says the commit they were read at, or the
  worker merges main before reading.

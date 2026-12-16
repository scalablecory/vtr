# Self-review: rewrap tool and mutate's unclosed files

- Date: 2026-12-15
- Task: `tools/lint/rewrap.py`, and closing the files `tools/mutate/` left open
  (compile, oracle, and the lock `cli.main` held when called in-process)
- Plan item: `plan/tools.md`, "From the mutate tool items self-review (2026-12-15)",
  its first two sub-items
- Branch: `worktree-agent-aba689761da6a77b2`, work commit b0392471, merge bf9bab30
- Lead's merge notes: no conflicts; plan, docs_check and deps passed.

## Process

I did the small item (the unclosed files) first: one test and three mutations, then the
43-entry rerun in the background (about 8 minutes) while I wrote rewrap. That order
worked. On rewrap, I started writing before I had settled how a docstring's opening line
differs from its continuation lines. The first draft wired that in by special cases and
I threw it away. A row model of `(lead, text, continuation lead)` handles docstrings,
comments and Markdown in one splitter. Sketching that model before writing any code
would have saved the rewrite.

The best check was the in-memory sweep over all 2837 tracked files: idempotent, every
word kept, Python still parses. Running it before I wrote the fixtures would have given
me confidence in the design sooner.

## Inefficiency

- The first sweep took about 4 minutes. `rewrap()` looked up each target line with a
  linear scan over the paragraphs, so a full refill was quadratic; I replaced it with a
  line-to-paragraph map. The sweep's own check was also wrong: it compared whitespace
  words, and `#` and `//` markers legitimately move when lines refill, so it reported
  1688 false failures and had to run again.
- I tried a foreground `sleep` to wait for the sweep, and the harness refused it. I lost
  a turn.
- The mutate lock forced the two mutation runs (43 entries, then rewrap's 26) to go one
  after the other. That was expected, but it was the critical path.

## Rework

- I rewrote rewrap.py once (the docstring draft above). The cause was coding before the
  model was settled.
- 5 of the 26 mutants survived the first run. Four were real gaps in the tests: list-item
  boundaries, fences, indentation in a comment paragraph, and the limit read from each
  linter's file (both limits are 100, so the real files cannot tell the two sources
  apart). The fifth was a redundant guard (a comment after code), which `comment_row`'s
  anchored regex already rejects. I removed the guard and retargeted the entry. Writing
  the spec before reading which branches the fixtures exercise made those survivors
  likely.
- One unit test expectation of mine was wrong: I miscounted `"""aaaa bb"""` as 12
  characters (it is 13).
- The plan line I added was over 90 characters. I fixed it with the new tool.

## The work product

- rewrap.py is about 330 lines, all in one file. The C++ lexer (`cxx_comment_lines`) is
  rough: a `'` after a digit (a digit separator) is not taken as a quote, but other odd
  cases (a char literal holding `"`, a line splice) are not handled. If it ever misfires,
  that is where; it is fine for now.
- Markdown's 90 is a convention I measured, not a check, and the rules now state it. If
  the owner wants it enforced, the natural place is a `--check` step in `docs_check`
  that looks only at changed lines, but the 23 paragraphs already over 90 in
  `plan/tools.md` alone make it a ratchet, which is not worth doing now.
- A full refill joins short lines that may have been short on purpose. The tool acts
  only on lines the caller names, or on paragraphs it can shorten (`--fix`), so this
  stays contained.
- `cli.main` now wraps `run_main` in an ExitStack: a minimal change, and no spec `from`
  went stale.

## Scripts and tools

- The tree sweep (`scratchpad/rewrap/sweep.py`) is worth keeping as a test mode:
  `rewrap.py --selftest-tree` would refill every tracked file in memory and report what
  is not idempotent or loses a word. That would rerun the sweep cheaply after any change
  to rewrap.
- `mutate.py` had what I needed. `--match` with a regex took the affected entries
  directly (`'tools/mutate/(oracle|compile)\.py|held\.|lock'`), and `--indices` plus
  `--estimate` sized the run before I started it.

## Instructions

- The brief said "find it" about the line limit. I found 100 for Python and C++ quickly
  (py_lint, .clang-format), but nothing stated the Markdown width, and I had to measure
  it. Now that the rules state it, the next worker will not have to.
- No rule file covers `tools/**/*.py`. `code.md` loads only for C and C++ files, so the
  100-character Python limit is stated only in py_lint's docstring and in the code.md
  bullet I added. A `tools.md` rule file, or adding `tools/**/*.py` to code.md's paths,
  would load it for tool work.

## Recommendations

- rule: give `.claude/rules/` a path entry for `tools/**/*.py`, so a tool worker loads
  the line limit, the import-by-path advice and the rewrap mention.
- script: add `rewrap.py --selftest-tree` (the sweep above).
- script: have `check.py lint` print the matching `rewrap.py FILE LINE` command beside
  an overlong comment line that py_lint reports.
- agent: brief tool workers that a whole-tree in-memory sweep is a cheap oracle for a
  text-rewriting tool, and to run it before writing fixtures.

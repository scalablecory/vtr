---
paths:
  - "tools/**/*.py"
  - "tools/**/*.sh"
---

# Development tools

Tools may use third-party dependencies (`tools/README.md`); a new external program needs
a decision record (`CLAUDE.md`, "From scratch"). What follows is how tools are written
and proved here; `.claude/rules/tests.md` covers mutation in general.

- **Lint:** `tools/check.py lint` runs `tools/lint/py_lint.py` (100 characters a line).
  `tools/lint/rewrap.py FILE LINE` refills a docstring or comment paragraph after an
  edit; run `py_lint.py FILE` before editing a file's docstring, since lines already over
  the limit are flagged once the file is touched. Lint prints that command beside a long
  comment or docstring line it reports (C++ too, when the format step fails), and
  `check.py lint --fix` refills a long `//` comment before clang-format. After any change
  to `rewrap.py`, run `tools/lint/rewrap.py --selftest-tree` (20 to 60 s); `ci.sh deps`
  runs it only over the files changed since main (`--changed`).
- **Tests run on fixture trees,** never on the checkout: a mutant can widen what the tool
  writes, and a test that calls `main` with default paths writes the real files (a
  screenshots test's mutant rewrote `examples/hello-web/docs/README.md`, 2026-12-15).
  Pass every output path in a test. In a git fixture, a deleted and an added file get
  different content, or git reports a rename and hides the deletion.
- **Sweep the tree in memory first:** a tool that reads or rewrites the tree's files runs
  over every tracked file in memory (writing nothing) before its fixtures are written;
  the sweep finds the cases fixtures miss (rewrap, 2026-12-15).
- **Its mutation spec** (`tools/tests/<tool>_mutations.json`) runs the tool's tests under
  `mutate.py`. New entries run alone (`--only new` or `--match`; `--only branch` once
  they are committed); `--since main` on a spec
  whose oracles share one test glob selects all of them.
- **A Python test compares long sequences whole,** not with `assertEqual`
  (`.claude/rules/tests.md`).

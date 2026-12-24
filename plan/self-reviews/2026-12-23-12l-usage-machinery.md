# Self-review: phase 12l batch 0, the machinery of the usage guides

## 1. Header

- 2026-12-23. `plan/phase-12l-usage.md`: Batch 0, the index item, "Kept current". Brief:
  `plan/briefs/windows-pc-usage.md` and the PC lead's message.
- Branch `usage`, from 7cf9a4810; origin/main had not moved at the close. Written before
  the merge, at the lead's request, so nothing here knows how the merge went.

## 2. Process

- The proof came after the tools were written and before their tests. It should have come
  first: a guide written by hand for one small component, then the checks for what it
  needed. It changed the template three times (where the example's program is, that a
  shown part must stand alone, what a newcomer has to be told).
- The newcomer check was run last, on the proof's guide, and took 17 s. The program it
  wrote compiled the first time and printed what it had predicted, and it still listed
  seven guesses, four of which the guide should have answered. "It compiled" is too weak a
  result; the skill now asks for the guesses to be fixed too.
- The tools were committed before their tests, in a commit that says so. Writing the tests
  found one defect (a repeated fixed section gave two findings for one fault); the 96
  mutations found none.

## 3. Inefficiency

- A Bash command that began with `cat > /dev/null` waited on stdin for two minutes.
- One command with several shell edits in the proof's clone was refused by the edit hook,
  which guards every vtr checkout, scratch clones included. The edits were redone one by
  one. A proof in a scratch clone costs as many calls as real work.

## 4. Rework

- The line number in four test expectations was a guess (12, not 11).
- The replacement text of an Edit lost its trailing space in two files, which broke three
  tests: end a replacement on a visible character.
- `rewrap.py --fix FILE LINE` fixed the whole file and then failed on opening a file
  named after the line: `--fix` takes files only, the plain form takes lines.
- The skill told the reader to compile with `--link <name>`, which fails for a component
  that is only headers. Found by following the skill's own step.

## 5. The work product

- `status` cannot see the newcomer check, the intent review or the second reader, so
  "every step ok" is less than "done". The table's last line should not be quoted as
  progress without the batch's notes. Not fixable by reading the tree; the skill says it.
- "Checks its output" compares text. An example that prints little passes with little
  checked; a reviewer has to ask what the output proves.
- A friction is matched as text in an example. An example reformatted by clang-format
  still matches (white space is ignored), a renamed variable does not, which is intended.
- Any change to a public header asks for the guide, a private member included. If the
  CHANGELOG line becomes a habit instead of an exception, the comparison should learn
  what is private. Worth waiting for the first ten guides.
- `usage.py check` fails when a component is added until `usage.py index` is run. That
  is one more generated file for a new component, and two branches that each add one can
  conflict in `libraries/USAGE.md`; running `index` again resolves it.

## 6. Scripts and tools

- `rewrap.py --fix FILE LINE` should refuse a second operand that is a number and does not
  exist as a file, with the right form in the message.
- `probe.py --link NAME` could accept a header-only component and link nothing, as
  `check.py build --lib` already says "header-only, nothing to build".
- Finding pilots needed the components that no image of hello-web links. An ad-hoc script
  read the `vtr_library` calls; it misread some. `check.py list --users NAME` would answer
  it.

## 7. Instructions

Text for files this batch was told to leave to the Linux lead:

- `.claude/skills/merge-worker/SKILL.md`, "1. The brief": "A change to a component that
  has a `USAGE.md` updates the guide and its examples in the same commit, and keeps them
  its best showcase. `check_release.py` fails a branch that changes public headers and
  leaves both alone, unless the branch adds `Usage guide unchanged: <why>` to the
  CHANGELOG; read that reason at the merge."
- `.claude/agents/vtr-worker.md`, where it names `USAGE.md` guides: add "after changing an
  example, run `tools/usage/usage.py sync NAME`, which rewrites the guide's blocks; the
  `usage-guide` skill is the procedure".
- `.claude/skills/new-library/SKILL.md`: "Run `tools/usage/usage.py index` when a
  component is added (`ci.sh deps` fails until then), and write its guide with the
  `usage-guide` skill."
- `.claude/README.md`: `usage-guide` in the list of skills, and rows for the guide checks
  (enforced: `check_release.py`, `usage.py check`).
- `.claude/rules/cmake.md`: `vtr_example`'s `OUTPUT` and `DRIVER`, as `cmake/README.md`
  has them.

The brief says "every step" of the proof, and the phase counts the newcomer check as a
step while `status` cannot; saying which steps are computed would have saved the question.

## 8. Recommendations

- skill: write a component's guide before its README pass, and run the newcomer check
  before the grade: its guesses are the best source of frictions.
- script: the two messages of `rewrap.py` and `probe.py` in section 6.
- script: `check.py list --users NAME`.
- agent, skill, rule: the text in section 7.
- code: `hal/ti`'s example includes the register models from `tests/`. A guide's "Testing
  your program" cannot tell a user to do that; the pilot should decide where such models
  live for every driver.

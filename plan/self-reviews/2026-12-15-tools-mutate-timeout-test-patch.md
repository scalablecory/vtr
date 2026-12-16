# Self-review: mutate.py scaled timeout, --test, needs_patch before its patch

1. **Header.** 2026-12-15. Task: three `tools/mutate.py` items from `plan/tools.md` (a
   per-entry timeout scaled from the oracle's baseline; `--test NAME`; a `needs_patch`
   entry runs on the working tree while its patch does not exist). Branch
   `worktree-agent-a87b7f9967134bd6a`, work commit 36d1ca92, merged as 6ff72e89 with no
   conflicts; the lead's plan, docs_check and deps checks passed.

2. **Process.** I read `cli.py`, `oracle.py` and `spec.py` whole and the tests' fixtures
   before editing, which was enough; `since.py` only around `check_py_tests`. The order
   (timeout, then needs_patch, then --test) worked, each with its unit tests run at once.
   What I would change: run `py_lint` on `tools/mutate.py` before touching its docstring.
   It already had four lines over 100 characters, and lint fails any touched file; I found
   out only after my edits.

3. **Inefficiency.**
   - The docstring rewrap took about ten Edit/lint rounds. Each Edit that joined a short
     line onto a long one pushed the overflow down a line. Rewrapping each paragraph whole
     in one Edit would have taken one round per paragraph.
   - The `--since main` run selected 205 of 227 entries (about 36 minutes estimated,
     less in practice). The cause: every entry's oracle is a `tools/tests/test_mutate_*.py`
     glob, and I changed four of those test files. That was the right selection, but most
     of the reruns proved nothing new. `--test` (this branch) combined with `--since` can
     now narrow such a run.
   - Running the CLI test the first time also ran 45 s of the other cli tests. `-k` helped
     afterwards.

4. **Rework.**
   - The `--test` CLI test first used an entry with `test: x_test` and no `cmd`. `entry()`
     adds a `cmd` by default, so I deleted it. The whole-spec check before a selection then
     made the run exit 1 on an unknown ctest name. I switched to `cmd: tools/check.py test
     x_test`, which also covers the check.py path. Cause: I forgot that a selection checks
     the whole spec first, although I had read that code.
   - Seven spec entries went stale from my own rewrites. `--check-spec` showed them in
     seconds, and I rewrote each before the run.
   - A missed survivor that I caught before the run: my mutant that removes the
     `BUILDS` lookahead had no test input that could tell the difference. I added
     `tools/make_font.py` as a non-build word.

5. **The work product.**
   - The `BUILDS` word list in `oracle.py` is a heuristic. A `cmd` that builds through a
     word not on the list (a custom script calling ninja) gets a scaled limit, and its
     rebuild could be cut as a hang. An explicit `"timeout"` on such an entry is the
     only escape hatch. I did not survey the 61 `.py`-with-check.py entries beyond
     counting them.
   - The scaled limit's constants (5 times, 20 s floor) rest on no measurement of how much
     oracle times vary under load. A real spec run on a loaded machine would show whether
     20 s is enough.
   - The in-process `cli.main` test sidesteps the 20 s floor without adding an
     environment knob. The cost is ResourceWarnings from existing unclosed `open()`
     calls; closing them in `compile.py` and `oracle.py` would silence those.
   - `test_problems` grew a sixth parameter (`unwritten`). A small record for "the
     entry's patch state" would read better if a third state ever appears; not worth it
     now.

6. **Scripts and tools.**
   - A docstring or comment rewrapper, `tools/lint/rewrap.py FILE --lines A-B` (or every
     paragraph over the limit): it rewraps whole paragraphs to 100 columns, writes them
     to the scratchpad, and prints the line range for one Edit. That would have saved the
     ten rounds above. `py_lint` could also report the paragraph, not just the line.
   - `mutate.py --since main` has no way to say "only the entries whose mutated file
     changed, not those whose shared test glob changed". The plan's existing `--since`
     narrowing item (charconv callers) covers the C++ case; the same applies to tool specs
     whose oracle is one glob over every test file.

7. **Instructions.**
   - The brief's "Add mutation entries right after each test and run them" conflicts in
     practice with one spec whose oracles all share a 45 s test glob. I ran them all once
     at the end (205 in one background job), not after each test. Running them per test
     would have cost more wall time, with three overlapping `--since` runs. The rule
     could say a tool spec whose oracles share one glob runs once after the unit tests
     pass.
   - The brief said to tick the items in `plan/tools.md`. Two of them were plain bullets
     under a `[ ]` parent with siblings, and the rules say nothing about whether a ticked
     sub-item turns its plain siblings into checkboxes. I converted them to `[ ]`; the
     lead may prefer otherwise.

8. **Recommendations.**
   - script: `tools/lint/rewrap.py` for docstring and comment paragraphs (above).
   - rule (`.claude/rules/tests.md`): before editing a tool's docstring, run `py_lint` on
     the file, since any existing overlong lines become this branch's lint failures.
   - code: close the files in `compile.py` and `oracle.py`'s `compile(open(...))`
     calls.
   - script: measure the scaled limit on one large tool spec under a two-agent load (how
     often the 20 s floor or 5 times the baseline cuts a mutant that was killed before),
     and adjust the constants.
   - rule (`plan/rules.md` or `plan.md` rule): say how to tick one sub-item in a group of
     plain bullets.

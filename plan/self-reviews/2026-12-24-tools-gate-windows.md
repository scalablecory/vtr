# Self-review: `gate-windows`

## 1. Header

- Date: 2026-12-24. Task: no step of a gate passes with nothing checked (`plan/tools.md`,
  C62), and `usage.py refresh` for Windows components. Branch `gate-windows`, merged as
  933a677fc.
- The defect came up in 12l's batch 13b: the release step of `iocp`'s gate said ok, and
  had checked no component. The lead ordered the fix before the next guide, and a search
  for the same silence elsewhere. No fix was needed after the merge that I know of.

## 2. Process

- About 16 minutes from the order to the message that it was ready. The search for others
  was worth more than the fix: the dependency rules, the case counts and
  `usage.py refresh` also read linux-gcc alone, and `check_deps.py` had never seen
  `hal/windows/`.
- I would run each step of the gate by hand on one Windows component first, and read what
  it says that it did. I began with a `grep` for `linux-gcc`, which finds the name and not
  the silence. The standalone step has no such name: it built the library alone, ran no
  test, and said nothing about it.
- The components were then fixed one guide at a time, and G60 (the whole release run takes
  them too) waited for the last. That order was right: a whole run that fails on six known
  components hides a seventh.

## 3. Inefficiency

- One `ci.sh deps` run, stopped after some 40 seconds, was on a half-merged tree. The
  merge and the start of `deps` were separate commands sent together, and the second did
  not ask whether the first had succeeded.
- The mutation run of five specs took some four minutes, and one of its tests needed
  another edit afterwards. A look at the whole diff before that run would have shown it.

## 4. Rework

- **Five problems in the mutation specs**, stale entries among them, whose quoted lines I
  had rewritten in `tools/gate.py` and `tools/usage/`. `--check-spec` found them before
  the commit, but after all the edits. The worker's brief says to run it at once after
  rewiring quoted code; I did not.
- **A conflict in `check_deps.py`.** `consumer-build` had added a function where I had
  added one. Both stayed. A claim names components, not tool files, so neither of us knew.

## 5. The work product

- `check_release.read_presets` reads every preset's CMake files without a configure, and
  now gives tests, examples and components. `compliance.py check` still reads linux-gcc
  alone (G61) and could take the same.
- For a while a whole run named the Windows components as `[unchecked]` and passed. That
  was honest, but only until G60; a line that nobody has to act on is soon not read.
- What I did not look for: a project outside the tree. The standalone step configures a
  component as the top project, where its tests exist. As a guest it has none, and
  `log-windows` and `iphelper` did not configure there. A fresh reader of a guide found
  that hours later; `consumer_every_library` on windows-clang now holds it.

## 6. Scripts and tools

- **A gate step should say how many things it checked, and fail at 0,** in one place
  (`step` in `tools/gate.py`) and not in each script. Today `check_release.py` and the
  standalone tests each have their own rule, and the next step can forget it. Input: the
  count that a script prints in its last line. It would have made this defect impossible.
- Scratch programs compared the tests' labels and the components that each preset has. The
  second is worth keeping: `tools/check.py list --presets NAME`, which presets have a
  component and its tests.

## 7. Instructions

- `.claude/skills/new-library/SKILL.md` gives `check_release.py build/linux-gcc --only
  <name>` as "what ci.sh release checks". For a Windows component that was untrue until G60.
- "Never filter a check's output to its last lines; read the log it names, or its summary,
  whole" matters when a step says ok, too: "0 components checked, 0 failed" stood in the
  log under an `[ok]`.

## 8. Recommendations

- Code (`tools/gate.py`): a step that reports 0 checked fails, in the common function.
- Script: `check.py list --presets NAME`.
- Agent (`vtr-worker.md`): "a merge and the first check after it are one command, joined
  by `&&`".
- Rule (`tools.md`): a tool that reads one preset says which in its output, and what it
  therefore leaves out.
- Claims: name the files under `tools/` that a branch changes, not only the item.

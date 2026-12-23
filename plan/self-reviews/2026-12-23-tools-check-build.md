# Self-review: what `check.py` builds, repeats and refuses

## 1. Header

- 2026-12-23. `plan/tools.md` A36, E17, E18, B25, B1, B2, B3, B22; B26 filed. Brief:
  `plan/briefs/windows-pc-tools.md`, with the lead's brief for batch 3.
- Branch `tools`, from d32a1d2bf. Written before the merge, at the lead's request.
- The lead's notes: look for the cause before building the guard (which tests name no
  target, and which CMake helper adds them); a refusal must never count as a kill.

## 2. Process

- Counting first was right. One helper, `vtr_qemu_test`, added 63 of the 87 kvm-x86_64
  tests without a target, so the cause was fixed in a day and the guard is now only for
  new tests. I had designed the guard alone.
- I called the labels done after nine presets. The lead asked for the two I had only
  mentioned as not counted, and linux-aarch64 had 149: CMake puts the emulator before the
  program, and `test_build_targets` read only the first word. "Not counted" should have
  been a task, not a remark.
- B1, B2, B3 and B22 are one commit, although the brief asks for one each. They share
  `cmd_test` and `cmd_build`, and I wrote them together before testing the first.

## 3. Inefficiency

- The mutation entries were written in one go, before any of them ran, because the
  measurement window came between. All but one were killed at the first run.
- 10 minutes was too short for the closing run of `mutate_mutations.json`'s 37 affected
  entries (7 to 15 min said). The new limit stopped it cleanly with 13 verdicts, and the
  command it printed ran the other 24. Without A36 I would have had to ask or guess.
- The Pi worker's "14 min said, 2 min taken" came from the old estimator: batch 2 is on
  `tools` only. Tools that every worker runs are worth merging before the batch after.
- `collect.py --ab-rev` waited 60 s for the machine lock and was refused beside another
  worker's build. The old binary, built before the lock, was then thrown away and built
  again (9 s).

## 4. Rework

- The label commit aa8907477 used `list(TRANSFORM)`, which `tools/cmake_tests.py` does not
  read. `--check-spec` then said that it left the tests of five presets unchecked, and
  still ended with no problem of its own. I saw it only because I read the lines. Cause:
  I ran the CMake configure and the label count before that commit, but not
  `--check-spec` or `cmake_tests.py --self-test`.
- The first `tools/build_at.py` called `check.run(cwd=...)`, which did not exist yet, so
  its tests waited 120 s for a build that never started. The helper now fails as soon as
  the process ends.
- One mutant was invalid: the test waited 20 s, the limit of a mutant's run. A bounded
  wait in a test needs a bound below that limit.
- Four existing fixtures mocked everything that `cmd_test` called and so ran the real
  `ninja` once it did a dry run. They mock `planned_steps` now.

## 5. The work product

- `tools/check.py` is about 1,800 lines. `gate` and `lint` could each be a module of a
  package, as `tools/mutate/` is. Worth doing before the next item that adds to it, as a
  move of its own.
- `--before` runs the test's command without ctest, so it refuses a test that ctest judges
  (WILL_FAIL, a pass expression). None of the QEMU tests I looked at is one.
- `build --at` keeps no build tree between runs. With a warm ccache core_bench took 9 s;
  with a cold one, an image takes minutes. A kept tree per revision would be faster and
  would need a limit on its disk use.
- The 300 and 600 steps are B1's numbers. With every test labelled, no whole tree of the
  thirteen presets is built for a test unless someone adds a test without a label.

## 6. Scripts and tools

- The label coverage check (does a test's label cover each file of the build tree its
  command names?) was a scratch script. It belongs in `build_target_labels.py`: B26.
- `mutate.py --check-spec` should fail, or count as a problem, when it cannot read a
  preset's CMake files. "Unchecked" is easy to miss at the end of a long output.
- `collect.py --ab-rev` could keep the old binary when the lock refuses.

## 7. Instructions

Four lines under `.claude/` name commands that are refused now (`build` without a target
exits 2 and names `--all`). They are the Linux lead's to change:

1. `.claude/skills/debug-network/SKILL.md`, line 27.
   Old: `tools/check.py build                      # web_app_tap, web_app_linux (and *_test)`
   New: `tools/check.py build web_app_tap,web_app_tap_test,web_app_linux`
   (there is no web_app_linux_test target).
2. The same file, line 28.
   Old: `tools/check.py build -p kvm-x86_64        # web_app_uefi.img, web_app_uefi_test.img`
   New: `tools/check.py build -p kvm-x86_64 web_app_uefi,web_app_uefi_test`
3. `.claude/agents/vtr-worker.md`, line 82.
   Old: `` `tools/check.py build -k` list its callers. ``
   New: `` `tools/check.py build --all -k` list its callers. ``
4. The same file, line 328.
   Old: `` or `check.py build -k`, examples included) ``
   New: `` or `check.py build --all -k`, examples included) ``

The same file's line 45, "an unconfigured preset builds the whole tree on first use", is no
longer true of a named test: it builds that test's targets.

## 8. Recommendations

- agent (`vtr-worker.md`): the four lines above, and line 45.
- rule (`cmake.md`): after a change to a CMake helper, run `tools/cmake_tests.py
  --self-test`; it reads fewer CMake commands than CMake does.
- rule (`tests.md`): a bounded wait in a tool's test ends well before 20 s, the least
  limit of a mutant's run.
- script: B26; `--check-spec` fails on a preset it cannot read; `collect.py --ab-rev`
  keeps the old binary when the lock refuses.
- code: `tools/check.py` as a package, as a move of its own.

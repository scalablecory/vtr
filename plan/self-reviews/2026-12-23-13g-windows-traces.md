# Self-review: stack traces of throws on Windows

## 1. Header

- 2026-12-23. Phase 13g: `hal/windows/throw-trace-windows`, decision 0230.
- Branch `windows`, 731d77e32 to 6b6566812, accepted and pushed by this PC's lead.
- The lead's notes: a trial merge with `hyperv` (697d440db) and `pi` (d25605330) conflicts
  only in `PLAN.md` and the decisions index; six Linux test programs pass on it; the eight
  patches still wanted apply.

## 2. Process

- Probing the runtime with small programs before writing the component was right: the copies
  that `std::current_exception` and `std::rethrow_exception` make decided the design.
- I should have probed the ends of an exception in the same way. I planned the table's
  clean-up around an SEH `__except` that never ends the exception. The first test run showed
  that the runtime does end it, so the case and the header's text were written twice.
- The tests for the stale records should have come with the clean-up. They were written after
  it and at once found that a rethrow did not free what lay below it.

## 3. Inefficiency

- The gate ran twice, about 5 and 4 minutes. The first failed on names of output files
  (section 6), which `--only tests` would have shown in seconds before the batch.
- `mutate.py --estimate` said 76 minutes for 23 entries; the run took 3 min 8 s. It has no
  history for a new spec and counts every entry of a cross preset as an image's.

## 4. Rework

- **A test that proved nothing.** The case about the runtime's frames compared handlers with
  each other, and all had the same extra frames. Two mutants survived. It now compares with
  a throw from outside a handler, frame by frame.
- **A leak in a test.** Leaving `std::rethrow_exception` without unwinding leaks the pointer
  it takes by value, and with it a record. Six later cases failed for it. The test now calls
  the runtime's function below it.
- **Marks in a mutant.** Deleting a condition left a function unused, which does not build
  under `-Werror`; `(... || true)` does.
- **An index off by one.** I took entry numbers for `--only` from line numbers, and ran two
  unrelated entries. The tool says that it counts from 0; `--match` avoids the question.
- **The benchmark request** named a command that could not work, `collect.py` with Windows
  programs. The lead ran them by hand. I should have run it with `--runs 1` first.

## 5. The work product

- The shape is good for its size: one source of about 380 lines, one table, no state in a
  program that does not select it.
- `released()` counts a `std::exception_ptr`'s references down itself, which rests on a
  layout that no header states. Without it two threads could leave a record behind. A table
  that tolerates a stale record until its address is used again would do without, at the cost
  of slots. Not worth changing now; the tests fail if the layout changes.
- The test for a handler outside the runtime only imitates one. A DLL with a runtime of its
  own, built by the test, would be the real thing.

## 6. Scripts and tools

- **`check.py gate`** takes any argument under the component's build directory for a target.
  A command's `-o FILE` is one, so a link test must name its output after a target. It could
  skip what follows `-o`, and `.lib` beside `.a`.
- **`tools/cmake_tests.py`** cannot read `list(REMOVE_AT)`, and `--check-spec` then leaves
  every test name of the preset unchecked with one line of notice.
- `mutate.py --estimate`: one measured oracle of the same preset would be a better guess than
  the image default.

## 7. Instructions

- `tests.md` says how to disable a call or a condition in a mutant, but not that removing a
  function's last use fails the same way as removing a variable's.

## 8. Recommendations

- script: `check.py gate` skips the file after `-o` and counts `.lib` as a library.
- script: `cmake_tests.py` reads `list(REMOVE_AT)`, or `--check-spec` fails where it cannot.
- rule (`tests.md`): the last use of a static function, beside that of a local.
- prompt: a `MEASURE:` request names a command that has been run once with one repeat.
- code: a DLL with its own runtime in `throw_trace_windows_test`, when one is needed.

# Scratch: tools batch 6, stopped for a reboot (2026-12-23)

Remove this file in a commit before the report.

Done and committed: A38 (dadf1f5de), B4 (a642adc08 and its follow-up 4a1a12029), C17
(4905d03c8, fixed in d367f739f), E2 (c7495a27b; 30 mutants in deps_reach_mutations.json
killed, one ci_sh entry rerun and killed; `ci.sh deps` itself not run since).

B26, half done in the WIP commit (`tools/tests/build_target_labels.py`, its tests,
`tools/ci.sh`, `test_ci_sh.py`). On the real trees it finds 0 uncovered tests (linux-gcc,
linux-clang, linux-asan, five no-OS presets), 2.5 s. One new test fails,
`test_a_file_that_no_step_makes_is_not_asked_for`. Next:

1. In `Makes.__init__`, drop `cd DIR &&` from a POST_BUILD line before taking its words
   (`re.sub(r'\bcd \S+ &&', '', line)`): the directory counts as a file made.
2. In `Makes.missing`, `makers = {file} if file in self.inputs else
   self.after.get(file, set())`: a program that a POST_BUILD only runs is not made by it.
   Test: a `vtr/w/tool` step in the NINJA fixture, run by the POST_BUILD, not in app.elf's
   inputs; label app.elf, file vtr/w/tool, must fail.
3. Specs: `build_target_labels_mutations.json` #0 (its `from` occurs twice now: quote more
   of the line, or change the line in `uncovered`) and #6 (`return 1 if lines else 0` is
   followed by `cmd_configured` now, not `main`); then a mutant for each new rule.
4. `cmake/README.md` ("ctest labels", the `linux-gcc --check` paragraph) and
   `tools/README.md` (`build_target_labels.py PRESET --check`): `--configured --check`, and
   what it does not see (a file a script finds without it being in the command). Tick B26.

Then: the A39 sample (five specs, `--spec F --check --compile`, inside ten minutes, count
only); a gate hides `ci.sh deps`' `[skip]` lines on success (`gate_script` in
`tools/gate.py`: consider printing them); merge origin/main (8755a245f or later); batch
gates; self-review; report.

For the report: the 2 pairs B4 missed were `libraries/net/quic/tests/adapter_test.cpp` and
`libraries/net/quic/examples/hq.cpp`, both including `credentials.hpp` of
`libraries/security/tls/examples/`: a header in a directory another target adds to its
include path, hidden by a public header of the same bare name. After the fix 0 of 16,382
pairs are missed (linux-gcc, linux-clang, kvm-x86_64, qemu-aarch64, windows-clang).
A38: 19 entries repaired, all killed, no survivor. E2 on the PC, load 1: the unit tests
take 130.8 s whole and 10.6 s with `--documents`; the whole stage took about 145 s before.

For the self-review: B4 was committed with 2 stale spec entries and C17 with a failing
`decisions.py check` and a broken `build_target_labels.py`, because check and commit were
joined by `;` and read through `tail`. `.claude/rules/tests.md` says "the gate's standalone
step in `tools/check.py`": it is in `tools/gate.py` now. No tool splits a Python module.

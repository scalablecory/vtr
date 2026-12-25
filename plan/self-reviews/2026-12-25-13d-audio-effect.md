# Self-review: an effect for everything that a Windows output plays

## 1. Header

- 2026-12-25, phase 13d section 6 ("Contour in Windows' own audio path"), decision 0254.
- Task: change the record as the lead asked, then build its first part: an APO that a test
  of ours calls, Contour's DLL, settings with strength, tests, guides.
- Written with the branch, as the brief asked, and so before the lead's merge. What fails
  after the merge is not in it.

## 2. Process

- The prototype of the first message was worth its time: how a DLL exports its class
  factory, how the object is aggregated, and what silence does were known before the
  design.
- The split into a portable library and a Windows one came while building. It belonged in
  the record's first draft: "which part names nothing of Windows?" is the first question
  for any component in `hal/`, and only that part gets the fuzzer, ThreadSanitizer and the
  Linux gates.
- I would write the guide's examples before the tests. The guide's checks (a whole `.cpp`
  first, a section for a task, each example file held by an output) changed the examples
  after the tests and the mutants had run.
- `usage.py status`, `check_release.py` and the lint should have run at the first commit
  of the component, not when all was written. The names of the test files, the full paths
  in `## Files` and the freestanding probe were all found late.
- One commit for the whole part is too large. The portable library stood alone after its
  tests and could have been committed then.

## 3. Inefficiency

- The mutation run was stopped at 10 minutes with 4 entries left, since I ran both specs
  in one job. Two jobs, one after the other, need no second start.
- Many reruns (I did not measure the time) went into finding that a test's sound was so
  loud that the limiter always worked: two chains that differ in history then differ in
  samples. Two scratch programs settled it. The test's noise is quiet now, and a comment
  says why.

## 4. Rework

- **A setting that is refused also blocked "off".** The object kept all old settings when
  one knob was refused, strength and the switch too. Cause: the record said nothing about
  a refusal while playing. Found by asking what a listener does then: they switch it off.
- **The DLL's code was never locked.** Windows refused, since the DLL is larger than what
  a process may lock at first, and the object only logged it. The tests counted log lines
  relative to the start, so they passed over the line. Found by printing the log. The
  limit is raised now, and a test asks Windows whether the page is locked.
- **Three wrong mutation entries:** one oracle by the wrong number (`refused_6` for
  `refused_2`), one comparison that is always true and so does not compile, one that
  survived because the test never asked a second time. The last was a real gap in the
  test.
- **The Windows library included a `detail/` header of the portable one.** `check_deps.py`
  refused it in the closing gate. It is a public header now, `host.hpp`, and it should have
  been one from the split on: it is the contract between the two libraries. Running
  `ci.sh deps` at the first build of the second library finds this in two minutes.
- **Commas in a linker option:** CMake's `LINKER:` splits `/EXPORT:Name,PRIVATE`. It needs
  `SHELL:-Xlinker`.
- **Names that Windows' headers take:** `nan`, `near`, `far`, `small`. The portable tests
  got `no_number` after they had passed on Linux.
- `decisions.py governs --write` rewrote 55 records that are not mine, and I took that
  back.

## 5. The work product

- `audio-effect` is small and useful without Windows: a player with a knob needs it too.
- `settings` wants an interface of Windows from its caller. That is honest, since no
  program can get one here yet, and it is the first thing to change after the experiment.
- `testing::engine` finds calls of Windows by hooking the DLL's import table. It cannot
  see a call through a pointer that the DLL got otherwise. The guide does not claim that.
- An effect that was refused at the start stays refused until the output starts anew. A
  new chain while the format is locked would need memory from the engine's thread. Worth
  doing only if a real effect meets it.

## 6. Scripts and tools

- `decisions.py governs --write` takes no record to restrict itself to. `governs --write
  NNNN` would have spared the 55 files.
- A program linked for Windows from a scratch file: `tools/probe.py` has no Windows form,
  so I kept a script of my own (`make.py`). `probe.py --preset windows-clang` would do it.
- `check_release.py` could say "name it `tests/audio_effect_windows_object_test.cpp`" with
  the component's own name in it, in place of the pattern.

## 7. Instructions

- `tests.md`: "A component's test file is `tests/<component>_<topic>.cpp`". The test's own
  name may differ, and nothing says whether it should.
- The usage guide's rule that a guide begins with a whole `.cpp` fits a program. For an
  effect the first thing to show is a header, so the guide shows the DLL's two lines
  first.
- The worker file says both that the self-review is the last step after the merge and, in
  the brief, that it comes with this part. The brief won.

## 8. Recommendations

- Script: `decisions.py governs --write NNNN...`, for one record.
- Script: `probe.py --preset windows-clang`, which runs the program too.
- Skill (`new-library`): run `check_release.py` and `usage.py status` on the skeleton,
  before the tests are written.
- Rule (`drivers.md`): a component in `hal/` first says which of its parts names no
  system, and that part becomes a portable library.
- Rule (`tests.md`): a bit-for-bit test of a chain uses a sound that keeps every limiter
  and compressor at rest, or says why not.

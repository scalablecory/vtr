# Self-review: an effect in Windows' audio path, part 2 (13d section 6)

- **Date:** 2026-12-25. **Task:** the 16 findings (AEW-) of the review of `audio-effect`
  and `audio-effect-windows`; before them the program `contour`, the list of outputs and a
  draft of the listener's guide.
- **Branch:** `worktree-agent-ae9ac0d75cca265f3`, reported at 0863595bd.
- **The lead's notes:** merged in the lead's checkout, `PLAN.md` regenerated, no other
  conflict; no hash was given and it was not on `origin/main` when this was written.
  AEW-12 stays as it is. Asked afterwards: `audio_effect_threads_test` on linux-tsan
  (passed, 3 cases, nothing to mend), and the section after "Rework".
- The first part's self-review is `2026-12-25-13d-audio-effect.md`.

## Process

- **The object was rewritten in one go** for AEW-02 and 04 to 09, and its tests came after
  it. They were the same few functions, so that saved builds. But no new test ever ran
  against the old code: that each fails without its fix is shown by mutants alone, and I
  chose those. The reviewer's probes were at hand, and I should have made them cases first
  and seen them fail.
- **The program was finished before the findings,** as asked. Its README then needed a
  second pass, and so did decision 0254 and the plan.

## Inefficiency

- **The gate was started before the release check had seen the documents.** Both gates
  stopped at precheck: a guide that did not change with its header, and a quotation that
  the README does not hold. `gate NAME --only release,lint` says both in 40 s. The failed
  attempt, with the fuzzing and the dependency check in the same job, took 275 s, and the
  gates ran again (369 s).
- **`ci.sh deps` ran three times** at the close: once alone, and in each of the two gates
  (96 s and 121 s). The one alone bought nothing.
- **The sizes in 0254** were taken with a scratch file of `size_is<sizeof(...)>` errors,
  for the second time in this item.

## Rework

- **Two names too short and an event handle that was never closed,** in my new test of
  calls that must not wait. The format step had reported the names just before the commit,
  but the commit's checks do not include that check, and I read its output after the
  commit.
- **My own line about the review in the plan** collided in meaning with the lead's, which
  had reopened the items meanwhile. I had not fetched since the review came in.
- **The review's index said "13 open"** after I ticked the lead's wording: it does not
  read "`AEW-01` to `09`" as a range when the ids stand in backticks. "AEW-01 to AEW-09"
  works.
- **A test that could have opened a real output's store.** For `output.cpp` I proposed a
  mutant that skips the question whether an effect is installed; the test behind it would
  then have gone on to the default output. I saw it before it ran. The test now names an
  output that does not exist, so that no fault can get further. This was the closest that
  the work came to breaking a limit of the brief.

## What the first tests needed, to find these without a reviewer

- **AEW-01, the manifest.** The rule was in our own record ("no embedded manifest"), and I
  checked that the option was given. Nothing looked at the file. It needed one line for
  each rule about the finished file, with a check of that file: no manifest, which
  exports, which imports. The test's engine is the right place, because it stands for
  Windows: it should refuse whatever Windows is said to refuse. Mine loaded with
  `LoadLibrary`, which is content with a manifest, so every test passed on a DLL that the
  real engine rejects. A mutant that takes `/MANIFEST:NO` away would have survived, and
  told me the same.
- **AEW-02, the format that outlives the DLL.** `DllCanUnloadNow` was tested for the one
  object I thought of. It needed the list of everything that leaves the DLL with a count
  of references: the factory, the effect, the format. For each, one case: hold only this,
  release all else, ask. The list is short, and I never wrote it. The fixture hid it as
  well, since it released the format before the effect, as a tidy caller does. The engine
  promises no order.
- **AEW-04, the object that could be paged out.** I had asked Windows which pages were
  locked, for the code only, because the code was what had failed. It needed the question
  from the other side: what does `APOProcess` read? Its answer is a list: the DLL, the
  chain, the object through `this`, the engine's buffers. Then the same query for each.
  The record even said "the object itself is on the heap", one sentence before "the audio
  call allocates nothing", and the plan's ticked line said "no pageable memory".
- **What the three share:** a rule with "no", "every" or "all" was tested on the example
  that I had in mind. Before the tests, each such rule needs its list of things, and a
  case for each one. The mutants could not help: they change code that is there, and all
  three faults were something missing.

## The work product

- `faces()` with parts that are set once, and numbered reads, are simpler than what they
  replaced. Worth keeping.
- `audio_effect_windows_object_test.cpp` has nearly 1,200 lines and holds the fixture,
  too. It should be split before the next case, with the fixture in a header: formats and
  locking, blocks, settings and notifications.
- The watch cannot see a system call or a page read from the disk, and never will from
  inside. In the virtual machine a trace of the audio thread's page faults and waits can.
  That belongs to the installed test.
- Whether an effect is found among the packs or among the classes cannot be told apart on
  this PC. Two mutants survive for it. The virtual machine can kill them.

## Scripts and tools

- `tools/probe.py --sizeof TYPE[,TYPE] -p PRESET`: prints the sizes of types with the
  flags of a preset. It would have replaced the scratch file twice.
- `commit_checks.py` could run the source checks (`short-name` and the others) on the
  staged files. They take 0.2 s here.

## Instructions

- The worker file asks for `--only release,lint` "after each library's first commit, and
  before the first gate". I took that as done in part 1. It should say: again after the
  last change of a document.
- `drivers.md` lists, for a driver's promise, what ends it. It has nothing for a rule
  about the finished file, or about everything that a component hands out.

## Recommendations

- **rule (tests.md):** a rule with "no", "every" or "all" gets its list of things before
  its tests, and a case for each thing.
- **rule (tests.md):** a stand-in for a system refuses what the system is documented to
  refuse, and a rule about a finished file is tested on that file, not on the options.
- **rule (tests.md):** a finding with a repro becomes a case that is seen to fail on the
  old code, before the fix is written.
- **skill (new-library):** for a component that hands out counted objects, a table of
  these objects, each tested as the last one held.
- **agent:** `gate NAME --only release,lint` again after the last change of a document.
- **script:** source checks in `commit_checks.py`; `probe.py --sizeof`; ranges of ids in
  backticks in `indexes.py`.
- **code:** split the object's test before it grows.
- **plan:** the installed test records page faults and waits of the audio thread.

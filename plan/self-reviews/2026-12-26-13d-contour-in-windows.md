# Self-review: Contour's measured curves in Windows, and what the installer left behind

## 1. Header

- 2026-12-26, phase 13d sections 5 and 6, decisions 0254 and 0260; tools N95.
- Task: the whole round in the Windows machine with the sound of decision 0260, the old
  package upgraded by the new one, and what differs from the README mended.
- Branch `worktree-agent-ae9ac0d75cca265f3`, merged as `03da649be`. The only conflict was
  the generated part of `PLAN.md`. The lead's check round had just begun when this was
  written.
- The installer itself has a review of its own, `2026-12-25-13d-contour-installer.md`, and
  the machine too, `2026-12-25-13d-windows-experiment.md`. This one adds what the third
  round taught, and ends with what the next worker on `tools/winvm` has to know.

## 2. Process

- **The question about the user found the defect, not the list of parts.** "What does a
  user of the old one get?" needed a script of its own (install, set, install over it,
  remove, install). It showed that a removal left the settings. The parts had passed
  over it in every round before, since none set a knob and then removed.
- **The remains were in sight since the first round.** The record said "two empty keys of
  the effect", which was true of an installation that nobody had turned. I read "empty" as
  a property of the removal, and told the lead that it deletes the store, "by design". No
  code did so, and I had not looked. A sentence about what is left needs the state in
  which most users are: installed, used for a while, removed.
- The settings of the old version, read as the new one's, could have been seen at the
  design of 0260: "bass 5" would have been held at 1, the strongest. A knob whose meaning
  changes needs a new place in the store, and the question belongs to the change of the
  knob, not to the run in Windows.
- The upgrade and the curves went first, as the lead asked, and that was right: the fix
  that came of it changed the removal, on which nearly every part depends. With the parts
  first, more than an hour of them would have been run twice.

## 3. Inefficiency

- The round could not start for want of room on `C:` (13 GB free of the 45 that the limit
  asks), which I learned after the build. `winvm.py check` says it in a second, and I had
  not run it first. It cost a stop, a report and a pause.
- Two starts were refused for a wrong list of parts. `--only` takes the installer's parts
  alone, and `--again` takes any: `contour` is a step of the experiment, and is run again
  by `--again contour` without `--only`. And `--only` with a part that is not done yet
  beside parts to be done again needs the names in both lists.
- The report prints the results of every part since the first day, 28 KB of it, the old
  ones beside the new. I cut and searched it by hand after each round, and once nearly
  read an old line (+5.0 dB, "bass 5 dB") as a new one.

## 4. Rework

| what | why |
|---|---|
| the removal forgets the settings | never tried after use; see section 2 |
| my statement that it did, taken back in the report | said from the design, not from the code or the machine |
| the help test read its file from the current directory | it passed in ctest and failed under `mutate.py`, which starts it elsewhere; it reads beside the program now |
| `contour_runs` taken out of ctest | it started `contour.exe help` on the owner's PC. Harmless, but the program can change a computer, and the rule is that none of those is started there |

## 5. The work product

- `forget_settings` passes over an output that does not open its store, in silence. That
  is right for a removal, which must not stop there, but `contour remove` could say that
  an output was not connected and may keep its settings. Worth a line when the installer
  is touched next.
- It is tried on outputs of the test, and in the machine on one connected output. With the
  output unplugged nobody has looked: the part "the card is taken out" sets no knob. One
  command there answers it.
- `retired_knobs` is a number that whoever changes a knob has to remember. The comment at
  `contour_effect.hpp` says so; nothing checks it.

## 6. Scripts and tools

- `winvm.py report --since RUN`, or `--last`: only the parts of the last call, a line
  each: name, faults, levels. It would have saved each search through the log.
- `winvm.py check` sees the room and the tools, but not whether the built files are older
  than their sources. That line is worth adding.
- The upgrade is a script in this worktree (`build/winvm-scratch/upgrade.ps1`, with the
  old package in `build/winvm-scratch/old/`). It should be a part, but needs an old
  program, which the repository does not hold. `--old FILE` for one part would do.
- `check.py gate` ended with "not passed on windows-clang at this code" for the three
  components whose windows-clang tests had just passed, and again after the command that
  it names. I did not look for the cause.

## 7. Instructions

- `vtr-worker.md`, "A program that can change the computer it runs on is never started on
  the owner's, not by a test either": right, and it came after `contour_runs`. A check
  could hold it: no `add_test` whose command is a program that carries an installer.
- The limits of the machine were in five messages. They are in one place now, below.

## 8. What the next worker on `tools/winvm` has to know

- **The limits**, from the lead and the owner: all of it inside the machine; no network;
  nothing changes on the PC itself, and `contour.exe`, `cut_off` and `night_install` are
  never started there; no window; at most 80 GB of images, with 60 GB free on their drive,
  and 45 GB free on `C:`; the ISO is only read; nothing of Microsoft's in the repository.
  A limit that stops the run is reported, not lowered.
- **Before a round:** `winvm.py check`, then build the `TARGETS` of `winvm.py` on
  `windows-clang`. The machine takes what is built, and does not say when that is old. One
  call at a time: a second one is refused.
- **Time:** the installer's parts take 1 to 6 minutes each, a whole round about 76, and
  the hour of sound 57 more. Windows' trial has ended: it switches itself off after about
  an hour, hence 55 minutes in that part. No start may last longer.
- **State:** each part begins from the snapshot `base`, so a part that failed leaves
  nothing for the next. After a restart of WSL the next call starts all afresh, the TPM
  too.
- **One question** is a script for `ask`, not a new part. Print the registry before and
  after: what is there says more than what a program answers.
- **How it is recognized:** the 1 kHz tone, 8.57 dB down at first. If the sound changes,
  `CURVES` and the levels in `installer.py` change with it, computed from the library
  before the run and not copied from it.
- **Waiting for the next round:** the hour of sound with the new curves; a removal with a
  knob set while the output is unplugged.

## 9. Recommendations

- **code:** `contour remove` names an output that may have kept its settings.
- **code:** the part "the card is taken out" sets a knob before the removal.
- **script:** `winvm.py report --last`; `winvm.py check` names built files that are old.
- **script:** the gate's last note about windows-clang, which contradicts its own steps.
- **rule (drivers):** a removal is tried after use, with every setting changed, and what
  is left is read as names and values, not counted.
- **rule (new-library, for what stores settings):** a knob whose meaning or unit changes
  gets a new place in the store in the same commit, with a test that old values are
  ignored.
- **agent:** "by design" in a report names the line that does it.

# Self-review: `contour install` and `contour remove`

## 1. Header

- 2026-12-25, phase 13d section 6, decision 0254 items 17 to 19.
- Task: the program that puts Contour onto an output of Windows and takes it away, tried
  in the virtual machine from the question to the empty registry.
- Branch `worktree-agent-ae9ac0d75cca265f3`, merged as `258418b00` without conflicts. The
  lead changed one thing after it: `vtr_carries_effect` makes the source depend on the
  DLL's file (section 4).

## 2. Process

- **The removal first, with steps that can be cut, was right.** One list of steps serves
  the installation, the taking back and the removal. The machine then cut it at 18 places,
  and none left anything.
- **The threat should have been tried when the design named it.** The design said that no
  DLL from beside `contour.exe` is loaded, and gave two linker and API settings as the
  reason. Both work, and neither reaches a DLL that another DLL loads. The step with the
  planted files came near the end. It took about a minute, and found that a stranger's
  code ran with an administrator's rights.
- **"While it plays" is how most people would install it,** and it came last as well. It
  failed too, and the mend (the audio service stopped) touched each step that restarts the
  card, so that every part of the machine had to run again.
- Both times the likely case and the dangerous case came after the thorough ones. With the
  order turned round, one whole round of the machine would have been enough.

## 3. Inefficiency

- **The parts of the installer ran in several rounds,** because the program changed after
  them. The last whole round took 2 hours and 17 minutes: about 76 minutes of parts and
  the hour of sound.
- **The hour ended without its last checks.** I knew that a Windows whose trial has ended
  may switch itself off after an hour, and still asked for 60 minutes. 55 would have cost
  nothing.
- **One queue for all parts.** The short parts that were in doubt ("while it plays",
  "planted files") stood behind the long ones that had passed before. The one that failed
  was known an hour later than it had to be.
- The owner asked what took so long, and nothing in the tree could say it: the parts print
  their minutes when they end, and nobody sees how many are left.

## 4. Rework

- **A DLL from beside the program** (`ntasn1.dll`, by way of `ncrypt.dll`). Cause: I took
  a setting for the property. Now six DLLs load late, and a test reads the finished file.
- **The pause of the audio service.** Cause: every trial until then played after the
  installation, none during it.
- **"What plays then may have to be started again"** was written before anybody had
  looked. The program that played has to be closed; to press "play" is not enough. The
  level of each second showed it, and the step before had only counted exit codes.
- **An old DLL inside `contour.exe`, by two ways.** I found that ccache does not know
  `#embed`. The lead found that `add_dependencies` waits for the effect to be compiled and
  not linked. I had the sign of the second in my hands: a build of mine ended "still out
  of date" with that very source named. I repeated the build twice, it passed, and I went
  on to ccache, which explained what I then saw. A message that does not come back is not
  explained. The lead's `OBJECT_DEPENDS` is right.
- **The guide's program that installs** changed form four times in half an hour. I read
  the checker's sentence and guessed, instead of reading `example_problems` first. One
  form ran the program in a test, on the owner's PC, without a word that lets it change
  anything. The permission check refused that command, and it was right to: a slip in that
  program would have installed a driver where nothing may be installed.

**Did an older DLL reach the machine?** Not in what the record rests on.

- The last whole round ran with a kept copy of the built files. Compared while it was in
  use, the DLL in its `contour.exe` and the `contour_effect.dll` beside it differed in 4
  bytes of 235,520: the link's time stamp. So it was the same code.
- "While it plays" was repeated with a later copy. There both programs hold the DLL
  exactly.
- The rounds before were not compared. The effect's code last changed at 13:20, before the
  first of them, and the last round repeated their parts, all but "sleep", which plays
  nothing.

## 5. The work product

- **Good:** the steps behind an interface, with a stand-in that fails or is cut at each
  call; undoing by looking at what is there, so that the journal says little; "on" only
  after the effect's own mark.
- **`audio_service.cpp` stands outside of that interface.** It is called from within three
  steps, so the stand-in never sees it and no test can cut there. As two steps of its own
  ("quiet", "sounds again") it would be tested like the others. Worth doing before the
  program goes to anybody else.
- **The volume is kept for one card, and the effect goes to a model.** The journal has
  room for one volume. With two cards alike the second gets Windows' own.
- **`status` does not say where Contour could go.** `look` knows it, needs no rights and
  changes nothing, and the program asks it only after the listener has said "install".

## 6. Scripts and tools

- **The rest of a long run:** `winvm.py run` could print, before it begins, each part with
  the minutes of its last run and their sum, and run first those that failed or are new.
  It would have answered the owner's question, and brought the failure an hour earlier.
- **What is inside a program:** I wrote a script twice that looks for the DLL in the
  `.exe` and counts the bytes that differ. `contour_program_test` does that now for
  `contour.exe`.
- **`winvm.py run --only`** prints the results of all parts, also of those that did not
  run.
- **`check.py gate`** says "not passed on windows-clang at this code" for this component
  directly after its tests have passed there. I did not look into it.
- **`check_release`** has no word for an example that must not run. A line in the
  example's registration that says so, with the reason, would be more honest than moving
  the program to `tests/`.

## 7. Instructions

- "Files change only through Write and Edit" and the harness's leave to use the shell for
  small edits disagree. I kept to the tree's rule.
- "Early checks: `check.py precheck NAME` after a component's first code commit" would
  have shown the guide's example without a test on the first day. I ran it after the merge
  of main, at the end.
- The brief's limits for the owner's PC say what may not be installed or registered. They
  do not say that a program which *can* do so is not to be started there at all, with or
  without a word. I now read them so.

## 8. Recommendations

- **rule** (`tests.md` or `errors.md`): what a design says no stranger can do is tried in
  the first round that runs at all, with a control that shows the attack works.
- **rule** (`tools.md`): a build that ends "still out of date" is explained before it is
  repeated: `ninja -d explain`, and the order of the two edges.
- **agent:** a program that can change the computer is never started on the owner's PC, in
  a test neither, whatever its words are.
- **script:** `winvm.py run`: the parts with their minutes before it begins, the doubtful
  ones first.
- **script:** `vtr_example`: a way to say that an example is only compiled, and why.
- **code:** the pause of the audio service as steps of the installation, so that the
  stand-in cuts there too.
- **prompt:** for whatever a listener does with the program, name the state that their
  computer is in: something plays, two programs play, a call is on.

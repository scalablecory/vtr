# Self-review: Contour's movement in the effect for Windows

- Date: 2026-12-26. Plan: 13d, section 6 (and the item of section 5 for
  `contour-windows`).
- Branch `worktree-agent-ae9ac0d75cca265f3`, reviewed at a34117eee, merged as 74871f6f9.
- The lead's notes at the merge: none but the quiet window, used the same evening.

## 1. Process

The knob itself was a small change. What it needed was found by measuring, not by reading:
the room for any movement would have made Still 10 dB softer, and a turn went 3.4 dB over
full scale, which the earlier version already did with its bass knob.

The new checks for the machine were written while the first mutations ran, and met a real
recording only in the machine. I would do that the other way round: feed each new measure
with the sound that the effect makes in a file, cut and shifted, before a machine is
started. `wav.cpp`, a scratch program that plays a file through the effect, existed by
then.

## 2. What the test machine cost, and what it found

About 3.5 hours on this day, of which 1.6 bought nothing:

| run | minutes | what it found that no test before it could |
|---|---|---|
| `contour`, and the movement until it stopped | 23 | on a busy host the user is logged on before the sound card is there |
| the movement, whole | 21 | a program's own volume acts before the effect. And two faults of my checks |
| installed and removed | 11 | nothing new |
| the curves | 8 | nothing: the levels of the run before, to 0.01 dB |
| the movement again | 18 | nothing of the effect; the control without Contour, which cleared it of the gaps |
| the card taken out | 9 | the settings go, too, when the card is away |
| turned while a tone plays | 3 | nothing new |
| an hour, void | 59 | that my measure depended on where its ten seconds began |
| an hour | 58 | the level and the memory stay; 11 of 330 pieces are off, cause not proven |

**The next batch can leave out:**

- The curves, when only `effects()` or a knob changed: the DLL plays the library bit for
  bit in `contour_windows_test`, and three rounds gave the same levels as the computation.
  One steady tone in "installed and removed" shows that Windows runs the DLL that was
  built.
- The hour, unless what the audio call keeps or allocates changed. Then once, on a quiet
  host: on a busy one its odd pieces cannot be told from a fault.
- Of the movement's part all places but one, and the restart of the machine, since the
  store is the one that the bass has. 18 minutes become about 6.
- "While it plays", which the movement's part now does with seven turns.

**What stays,** since only it can find something: installed and removed, whenever the
installer, the DLL's build or the INF changed; the card taken out, whenever the removal
changed; everything, for a new version of Windows. That is 20 minutes instead of two
hours.

## 3. Inefficiency

- The hour ran twice, 59 minutes for nothing. A run of ten seconds of the measure over a
  shifted file shows the fault: 3.7 dB on a sound that does not change.
- `--again` names a part that is not in the results after a run that stopped: the job
  ended at once with a text that I read two minutes later.
- A gate was started in the same call as a merge that had a conflict, and was stopped.
- The older entries of the example's spec ran only after the gate. They could have run
  while the hour did.

## 4. Rework

- Two mutants of `turned_down` lived: my turns met the worst phase of the tone by chance.
  A case with the seven worst turns, in eight phases each, kills them.
- The check for clicks: first the sharpest bend in each second, which a lost block has
  too. Then jumps that stand alone against pairs, with a recording without Contour as
  control.
- A quiet program was measured together with Windows' own sound at its start.
- The hour's check: a range, then a middle with a tenth of others. The first form compared
  quarters, which a surviving mutant showed to be of no use.
- **The recording of both hours was deleted by the script before anybody looked,** so 11
  odd pieces have no proven cause. It is kept now when something is off.
- One number of my report was too low: at 192 kHz the movement takes 0.81 % of the time,
  not 0.7, which was the measurement at a load of 22.

## 5. The work product

- `turned_down` is in the example, but any effect whose room follows a knob needs it. It
  belongs in `audio-effect` with its second user, not before.
- The rule for values beyond a stop is better in the store than in Contour, and changed
  every effect. No other one is in use.
- `installer.py` holds the parts, their expected levels and the hour's statistics in one
  file of 600 lines. The levels (`CURVES`, `MOVED`) were computed by a scratch program and
  typed in. A next change of the sound needs that program again: it should be in the tree.
- Still costs 14 % more time than the effect without the knob. In the 10 ms that is
  nothing; it is in the plan as a number.

## 6. Scripts and tools

- A program that plays a WAV file through `contour_effect` and prints the levels that
  `installer.py` expects: inputs the knobs, output the lines of `CURVES` and `MOVED`. I
  wrote it as `wav.cpp` and `expect.py`, outside of the tree. It would also have shown the
  fault of the hour's measure in a minute.
- `winvm.py run --again PART` for a part that is not in the results: do it, and do not
  end.
- `winvm.py run` could print a line when each start of the machine ends, with its minutes:
  I looked at the names of folders to know how far it was.

## 7. Instructions

- "While `mutate.py` runs, other files are free": probes that include a mutated header are
  not. A scratch program compiled in that time played a mutant, and I took its levels for
  the effect's until a None stopped the script. The rule names builds of the tree only.
- "What can still change a header comes before the mutation run" was kept, and paid.
- Nothing says that a measure of sound is tried on a known sound first. For checks of
  answers the rules say it in several places.

## 8. Recommendations

- rule (`tests.md`): a new measure of a recording runs over a sound whose value is known,
  shifted and with pieces lost, before the first run that takes minutes.
- rule (`tests.md`): a script deletes a recording only when its verdict is good.
- agent (`vtr-worker.md`): no scratch program on the headers while `mutate.py` runs.
- script: `winvm.py --again` for a part without a result; a line for each start.
- script: the levels of `installer.py` computed by a program of the tree.
- code: `winvm.py run --short`, with the 20 minutes of section 2, as what a batch runs.

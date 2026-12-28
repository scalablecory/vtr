# Self-review: the measuring kit, and what three blind trials taught

## 1. Header

- Date: 2026-12-27 and 28.
- Task: a kit that measures a real sound device between a computer's output and input, and
  ends in a page on which the song is heard through it, through Contour and plain.
- Plan item: phase 13d section 5, "Measure the owner's own ZOs"; its evening stays open.
- Branch: `worktree-agent-a8c3b3bd0cdaccd38`, final commit 1432bafc2, merged as 27bd48c80
  without conflicts. The lead added the claim and one sentence of the kit's README, on
  Windows' volume before the page is listened to.
- The program has never run on a real sound card. All that follows was learned from
  simulated ones.

## 2. The three trials

Another author wrote devices to mislead the kit and kept the truth until it had answered.

| Trial | Result | What it taught |
|---|---|---|
| first, 16 devices | 9 headlines right, 2 honest, 5 wrong; all 3 plain ones plain | I had given names to signs. Noise, overtones, a ringing filter and a crossover all move a number that I had called "the gain". A name now needs a sign of its own, and "plain" needs that nothing is left over |
| second, 18 devices and 6 pairs | 12 right, 1 half, 5 wrong; 5 of the 6 pairs right | Two measurements in one take contradicted each other, and the kit told only one: "plain" as the headline over a picture with 7.8 dB in the treble. The decibels of every follower were wrong (a limiter's 9.0 dB told as 3.9), and none of my cases had caught it. The page was up to 6.3 dB from equally loud, which is what the person hears |
| third, 24 devices | of 18 known kinds with other numbers 15 right, 2 wrong, 1 misleading; 14 plain ones all plain; of 6 new kinds none fully right | The kit knew the kinds it had met. A kind that nobody had thought of (a dead channel, a wire, a gain that moves by itself, sides that differ) still got the nearest name it had. And a true answer can mislead: an echo is a plain filter |

The last line is the measure of what is done. After the repairs 136 cases pass, but the
third trial's devices are known now too, and nothing shows that a seventh new kind would
do better than those six. The page says what the kit cannot tell, and that is worth more
than one more rule.

### What a kit's author cannot see alone

- **The kinds that are not in the list.** My 38 devices were the answers that I had built,
  each with a sign to find it by. An author who starts from what can go wrong with a real
  unit (a loose plug, a wire, a worn knob) finds other things.
- **That a sentence is true and misleads.** I read "plain filter" with the design in mind.
  The trial's author read it as the owner would.
- **The harm beside the verdict.** A dead channel's hiss was raised by 71 dB for the page.
  My tests asked whether the word was right, and none what would be played.
- **The hand at the computer.** Three quick presses of Enter began the loud test. A reader
  of the sound code found that; I had tested the order of the questions, each answered
  once.
- **How the numbers look from outside.** The trial's author computed equal loudness from
  the page alone, in another way than the kit, and found it up to 6.3 dB off. The kit's
  `loudness.py` does it that way now.

## 3. Process: what I would do first next time

1. **The page and the ways to a loud sound, before any verdict.** What reaches ears was
   judged last and changed most: the plugs' order, the soft start, the page's volume in
   the last two rounds. The table "every way from quiet to loud, and two things between"
   would have shaped the evening's order from its first version.
2. **"Cannot tell" and "nothing" as the first two answers**, with their devices: a wire, a
   dead channel, noise alone, a unit that is off. Each name is then added against them.
3. **A list of kinds by somebody else before the code**, only as names, without how they
   are made. The trials would then test the measuring instead of my imagination.
4. **Every number told is compared with the truth**, not only the name: a tolerance in dB
   for each case from its first day. The wrong decibels lived until the second trial.
5. **Other numbers for each repair at once.** Only in the third round did most repaired
   devices get two variants of mine. Before the repair the variants failed in other ways
   than the trial's own device did (a slew limit was silent at 20000 and "follows the
   level" at 13000), so one device alone would have been repaired for one of its faults.

## 4. Inefficiency

- `run.py` took 17 minutes at first, over the tier, then 10:29 from an empty folder. Now
  one run makes the recordings and the next reads them, and a class runs alone. Both cuts
  came after the lead had asked.
- In the last round I read all cases three times. One reading was for a single failure
  (steep through a poor card), which that case and the other poor ones would have shown.
- The first full run of the last round only made recordings: I had forgotten that rule of
  my own tool, and waited for nothing.
- `page.py` took 1:35 after a change of the kit, and its browser part 8 s of that. A page
  made once, with only its script replaced, would do for most work on the player.
- I went 43 minutes with 21 changed files without a commit, until the lead said so, on the
  day the PC lost its WSL.

## 5. Rework

| What | Cause |
|---|---|
| The verdict's rules, three times | rules chosen on known devices; each trial brought a class that they did not separate |
| The evening's order of plugs | the loop was watched for instead of made impossible; the plug as the repair came from outside, with the second look at the sound code |
| The page's rises, twice | the first was even in amplitude. I had tested "it takes 1.5 s" and not what is heard at 0.2 s |
| "To the ear" named cymbals for a unit that moves the bass | the song did not move it, all three numbers were 0.0, and the last branch won. I saw it only by reading all 24 texts; no check had asked |
| Overtones of one noisy step, jitter, a soft recording | the noise of a reading was not computed beside it. `verdict.hpp` now does for steady tones what it did for soft ones; it should do so for each reading |

## 6. The work product

- **Good:** `card.hpp` as the only seam to Windows made all of the safety testable. The
  parts that know nothing of the kit are in files of their own.
- **Weak:** `verdict.hpp` is a list of thresholds whose order matters. A reading should
  carry its own uncertainty, and a verdict be "beyond four times that". It is worth doing
  when the readings become libraries, not before the evening.
- **Weak:** three limits in the last round were set by that trial's devices (four times
  the noise, the sweeps' overtones above the noise, the softest step left out). The report
  says so; the code does not.
- **Open:** a mutant in `evening.hpp` that gives the first unit's cable instead of the
  last one's survives, since both simulated cables are alike. A second cable with another
  curve would kill it. It is a small thing, and worth doing before the evening.
- **Open:** `windows_card.hpp` has never run. Its first run is the owner's, and no
  simulation says how that goes.

## 7. Scripts and tools

- I ran the kit by hand on eight devices at a time to read all its sentences. `run.py
  --said CLASS`, one line for each headline, would have shown the wrong "cymbals" and make
  a trial's table.
- `kit read` writes a table beside the name it is given: 26 files landed in the
  repository's root. It should write beside the page.
- `probe.py` serves as the kit's build. No ctest test runs any of this, so a change in
  `signal-resample` or Contour can break the kit in silence.

## 8. Instructions

- "A mutant shows that a line is tested, never that a case is missing" (`vtr-worker.md`)
  is the short form of these trials, and it was there from the start.
- "Never adjust a threshold to a blind device without saying so" (the brief) was the most
  useful sentence: it kept the last table honest.
- The briefs came as eleven messages, some while a list was half done. The copy in
  `build/brief3.md` with "done" beside each part was the only thing that kept their order.
- Nothing in the rules speaks of blind trials. They found more than any gate here.

## 9. Recommendations

- **rule** (`tests.md`): what gives a name to something is tried by another author with
  kinds that its own author has not listed, before its limits are tuned; a repaired device
  gets two variants with other numbers; the numbers it tells are checked, not only the
  name.
- **rule** (`tests.md`): such a tool has "nothing", "missing" and "cannot tell" as its
  first answers, each with a device.
- **skill** (`merge-worker`): a trial's report separates known kinds with new numbers from
  new kinds. The two rates differed as 15 of 18 and 0 of 6, and only the second says how
  the next unknown device will fare.
- **code**: `kit read` writes its tables beside the page.
- **code**: a second simulated cable with another curve, against the surviving mutant.
- **code**: a small ctest test that builds the kit and reads one device.
- **plan**: when the readings become libraries, each returns its uncertainty.

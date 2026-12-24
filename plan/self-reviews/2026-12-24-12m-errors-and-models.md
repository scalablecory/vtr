# Self-review: words for errors, register models in public, and two guides

## 1. Header

- Date: 2026-12-24.
- Task: 12m's two shared items (`describe(error)` beside each error enumeration; the
  register models of `ti`, `sciosense`, `skyworks`, `rp2350` and `bcm2835` as public
  headers), and the guides of `sciosense` and `skyworks` (12l batch 15).
- Branch: `errors-and-models` (870060d71, merged as 98113a372).
- Lead's notes: only `PLAN.md` conflicted. The lead left out my new image sizes in
  `README.md` and `showcases/hello-web.md`: both files are the Linux lead's by claim. No
  defect found in the merge; its check round was still to come when this was written.

## 2. Process

- The pure move of the models was a commit of its own, then their names, comments and
  README lines. That kept the second commit readable, and the mutation entries followed
  the move with one path each.
- The form of `describe` went to the lead before the sweep. One answer (a value for "no
  error" has a text too) came back in time to be in every file.
- For the guides I went through each README's hazards before I called a reader, as the
  skill now asks. It found four hazards that no README had. The second readers still
  found 41 points, because a hazard list says what the library knows about itself. Most
  points were about the **board** and about **the second call**: what the pull on a pin
  does, what `slide` does after a `slide` that failed, what a loop does after a power cut.
  "Call it again after it failed" and "what does each wire read when it is loose, high and
  low" are the two questions that would have found the costly ones at my desk.
- The examples changed more than the text (seven of the nine). An example is code
  that readers copy, and I had tested mine only with the faults that I had thought of.

## 3. Inefficiency

- One gate for 21 components took 15 min 37 s and failed on two small things, lint on one
  file and one stale `.out`. Neither needed a gate: `precheck` runs the source
  checks, and I did not run it again after the rename that its own finding asked for. The
  repeat took 4 min 47 s for two components.
- `rewrap.py --check` lists each paragraph with a long line and has no form that fixes all
  of them. I called it once per paragraph from a loop, bottom up. It then joined two
  one-line README fields (`Untrusted input:` and `Footprint gate:`), which the release
  check reads by line, and I split them again by hand.
- Main was merged three times. `PLAN.md` and `libraries/USAGE.md`, both generated,
  conflicted in the last two.

## 4. Rework

- **`wav_meter_runs` failed once on linux-clang, and my report says "I did not find the
  cause". The cause was in the log that I had.** The line is `Unable to find build
  dependency: build/linux-clang/vtr/wav/wav_record`. The test needs a file that another
  test, `wav_record_runs`, makes (a ctest fixture). `check.py test wav_meter_runs` builds
  the program of the named test and not that of the fixture, so on a preset where nobody
  had built `wav_record` the fixture fails, and with it the test. It is not a flaky test:
  the load had no part in it (26 tests in 15.2 s), it fails every time after `rm
  build/linux-clang/vtr/wav/wav_record`, and it passes once that target is built. It
  passed later because the gate builds the whole component. I had read an excerpt that was
  cut two lines above the message.
  `fat_card_runs` has the same shape. The repair belongs in `tools/check.py`
  (`plan/tools.md`, E64).
- **A stale expected output.** I changed one text of `wav`'s `describe` after I had
  written the `.out` files, and did not write that one again. The gate found it.
- **A type name that a check reads.** `fb_config` in the firmware model became public with
  the move, and the release check wants a `valid()` for a public `*_config`. It is the
  model's state, so it is `fb_state` now. The first `precheck` after the move, two commits
  earlier, would have said so.
- **`skyworks`' keeper asked a chip for its status before it was ready** after a power
  cut. The driver's own header says in line 9 that nothing else may be touched before. The
  model counted it, in a counter that my example did not look at.
- **The image sizes.** I wrote generated numbers into two files that a claim gives to
  another lead. The claim names one of them by path.
- **A test name from memory** (`x509_test`) in the last run: it does not exist, so x509
  was not tested after the merge, and I said so in the report instead of looking the name
  up.

## 5. The work product

- **`describe`** is one shape in 15 libraries, costs nothing where it is not called, and
  one helper tests that each value has a text of its own. What it cannot do is name the
  chip: "nobody answers at this address" does not say which address. That belongs to the
  program, or to a call that knows the device, and is a question for 12m batch 10.
- **`acpi`'s `init`** gained a result that says why, for 13 bytes in every x86 image. The
  text for each refusal is linked only by a program that prints it.
- **The models** are now what a program's test needs, but they differ: `sciosense` counts
  inputs from 0 in the model and from 1 in the driver, faults are public members with
  names of their own in each, and "the power was gone" is `power_on()` in one and does not
  exist in others. One vocabulary for the faults of a model would be worth more than the
  next model.
- **`sciosense::drain`** gives 68 edges that nobody sent when its data line is low. The
  guide teaches the reader to look at `full`; the driver should say it. It is a line in
  12m.

## 6. Scripts and tools

- `check.py test` should build what a fixture runs (E64).
- `rewrap.py --all FILE`: every long paragraph, and never joining a line that begins with
  a README field's name.
- `usage.py write-outputs NAME`: build a component's examples and write every `.out`, then
  `sync`. I kept a shell script for that and ran it after each change; the stale `.out`
  came from a component that was not in its list.
- A conflict in a generated file (`PLAN.md`, `libraries/USAGE.md`) costs three commands in
  three calls, because the commit hook looks at the tree before a command line runs. One
  command that settles every generated file and stages it would do.

## 7. Instructions

- `vtr-worker.md`, "rerun `tools/readme_image.py measure --build --check` with that first
  diff, so a changed image size lands in the same commit", contradicts a claim that gives
  `README.md`'s numbers to somebody else. The brief should say who writes them.
- The `usage-guide` skill's step on hazards is right. Add the two questions of section 2.

## 8. Recommendations

- script: `check.py test` builds the targets of the fixtures that a named test requires.
- script: `rewrap.py --all`, and it leaves README field lines alone.
- script: write every `.out` of a component in one command.
- skill (`usage-guide`): "what if it is called again after it failed" for each call, and
  "what does each wire read when it is loose, high or low" for each pin.
- agent: a failure excerpt is read to its end before "cause unknown" is written; an
  unexplained failure is reproduced with the failed run's own preset and a removed target
  before it is called rare.
- code: one vocabulary of faults for the public register models.

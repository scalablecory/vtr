# Self-review: what somebody types to a Pico 2, and its converter and SPI (12m)

- **Date:** 2026-12-28
- **Task:** `text.read_line()` and `text.read()`, `pico::adc`, `pico::temperature` and
  `pico::spi`; decision 0280 items 12 to 15; two sub-items of
  `plan/phase-12m-apis-from-examples.md`
- **Branch:** `worktree-agent-a8bd0870b8e4bb2f1`, 1d0a4b12b, merged as 9b405b6ee
- **The lead's notes:** no conflict but `PLAN.md`'s generated part. The three QEMU tests
  of other boards that the report named as not run pass.

## Why a design that loses a script's commands was kept through two readers

The first version (1aec1017d) asked the port whether it echoes. A reader found that an
echo switched on in an open port made the board obey its own words. I answered with a
design that knew its own words again (ccdc2e389, 64fe69828: 407 lines more in the
headers). Of 200 commands sent at once with CR LF it gave 17. We took it out again an hour
and a half after its first commit (729368def, 364 lines less).

- **The case was named on the first day, and I put it in the wrong place.** The lead's
  first message asked for "one sentence and a working example of what a script sees". I
  read it as text for the guide. It was one line, ending in LF, with a pause after it: the
  one form that every design passes. Nobody asked how many lines, how fast, and with which
  end.
- **The model could not say it.** It drew the end of each line at random, so a world in
  which all 60 lines end in CR LF practically never came. 12,000 worlds passed and I took
  the number for coverage. A person's terminal and a script each have one line end for
  their whole life: that belongs to the world, not to the line.
- **The model checked only that nothing wrong is given.** A line that was lost and told
  counted as right. So a design that refuses nearly everything was perfect by it. No check
  said how much of ordinary input must arrive.
- **Each reader was asked about the harm that we feared.** My questions were all of the
  kind "can the board hear itself?". The repair was judged by the fault it cured, not by
  what it cost the user who does not have that fault.
- **The growth was a sign that I explained away.** It was the third repair of one symptom,
  each larger than the last, for a case that nobody has seen on a real computer.

**What would have shown it on the first day:** a table of who sends, before the design: a
person in PuTTY (CR, 5 characters a second), a serial monitor (LF or CR LF, a whole line
at once), `printf` (LF, one line), a program (CR LF, 200 lines at once). Each row is a
test that counts what arrives: 60 of 60, 200 of 200. The rows take ten minutes, and the
second one fails on ccdc2e389 at its first build.

**The line that would have asked for it.** The worker rules have "For a promise about what
comes over a wire: what can come, when, who looks when". It asks what can go wrong. Beside
it should stand: *"First the ordinary senders, by name, each with its line end, its rate
and how many at once; a test for each says how much must arrive. This test runs again on
every repair that refuses or throws away input, before a reader sees it."* In the brief,
one sentence was enough: "a script that sends 200 commands gets 200 answers".

## Process

The order (typing, reader, converter, SPI, reader, program, documents, mutants, gate) was
right. What I would do otherwise:

- **Weigh a repair against leaving the fault.** The lead asked which simpler rule I would
  ship if I began again. I should have asked it before ccdc2e389: the harm that stays is a
  limit of about a hundred lines, in a set-up without a known case, and one sentence in
  the guide.
- **Write a model from the data sheet's text about what goes wrong.** Three of the
  reader's eleven findings on the converter and SPI (a stopped clock, a trigger that comes
  too early, the select's level before the start) were faults that my driver and my model
  shared.
- **Run `check.py gate NAME --only early,lint` after the first commit of each component.**
  `adc_config` without `valid()` was committed at 11:18 and refused at 16:40.

## Inefficiency

- The closing gate ran three times: 116 s, 1,105 s and 979 s. The first two stopped on
  what the early checks name in a minute or two: `valid()`, a CHANGELOG line, three
  mutation entries that never ran, a label. With `-k` the second run went on for 16
  minutes after its one failure; I looked at it only at the end.
- `usb_device_typing_random_test` took 98 s when it was written, over the minute. A third
  of the seeds is enough.
- "Too few inputs" of `usb_device_fuzz` (216 in a minute) did not come back: 11,323 in 20
  s later. The cause is not known. I noted no load average with the slow runs, so nothing
  can be said now.

## Rework

- Typing: three designs, the last close to the first. Cause: above.
- The converter: a canceled capture wrote into memory that was gone; samples told as lost
  that nobody wanted; the reference 1 degree off. Cause: no table of who holds an address
  when the task ends.
- Two mutants showed lines that did nothing; they were removed, not tested.
- One fuzz run by hand wrote its finds into the committed corpus folder, since libFuzzer
  writes to the first folder it is given.

## The work product

`typing.hpp` is small and its limits are named. Two things could be better, neither now.
The converter's `valid()` costs 88 to 104 bytes in a program whose list has fixed the
configuration at compile time, where a `static_assert` would do. And `spi` sends zeros
while it reads, which an SD card and some displays do not bear; the plan has it.

## Scripts and tools

- `size -A` with a line of awk over twelve images, three times. `tools/footprint/` could
  print flash and memory of all images of a platform, and compare them with the README's
  table: `footprint.py table rp2350-pico2 --check`. It would have shown the five numbers
  that the merge changed.
- `check.py gate -k` could print a failure at once at the end of its price line, or stop
  when a check of the first minute fails, unless told to go on.
- `campaign.py` could write the load average beside "too few inputs".

## Instructions

- "A script of several parts", "the seven questions" and "what comes over a wire" are all
  about harm. No rule asks that ordinary input arrives (above).
- The worker rules let a repair grow. "The third repair of one symptom goes to the lead
  with the simplest rule and the harm it leaves" would have cost a message.
- I broke rules in small things: one Python script edited two headers, notes in `build/`
  were appended by shell, one fuzzer was ended by a pattern and not by its PID.

## Recommendations

1. **agent:** the sentence on ordinary senders above, beside "For a promise about what
   comes over a wire".
2. **rule** (`tests.md`): a model that permits a loss when it is told also has a bound on
   how much of ordinary input may be lost; what one sender does all its life is drawn once
   for a world.
3. **agent:** the third repair of one symptom is a question to the lead, not a commit.
4. **prompt:** a brief for input names one ordinary amount: "200 commands, 200 answers".
5. **agent:** the early gate after the first commit of each component is a line of the
   worker's list of what is done, with its result.
6. **script:** `footprint.py table PLATFORM --check`; the load average in `campaign.py`.

# 0260: Contour has the measured curve of one ZO

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-26)
- Date: 2026-12-26
- Phase: 13d (section 5)
- Governs: `libraries/media/contour/`, `examples/contour-wav/`,
  `examples/contour-windows/`

## Context

Decision 0247 item 20 gave `contour::enhancer` two knobs in decibels and `hold`, over a
circuit whose parts were guessed. The owner heard it beside an ordinary bass boost on two
songs (2026-12-25): "i can't tell much difference from simple boost and contour -- it is
very subtle", and "hold isn't what i was looking for -- i was looking for what made
smartvektor sound so great to me."

They had measured the unit that they mean, a ZO2 2.3, in 2012, at six steps of its bass
knob. At its strongest it is 14.8 dB up at 22 Hz; the enhancer ended at 5.5 dB. Filters
made from three of those curves were the answer: "the zo options sound great."

`research/projects/smartvektor-hardware.md` has the curves, their reading error and the
fit; `research/projects/digizoid-smartvektor.md` has the two patents.

## Alternatives

- **Free filters through the six curves**, a peak and shelves whose settings are looked up
  by the knob. It fits as well as one likes, and says nothing between the steps or below
  15 Hz. Not needed: the circuit fits.
- **The circuit with the unit's own parts.** The curves cannot tell them: they fix ratios
  and products of the parts, so many sets give the same sound.
- **`hold` kept, off by default.** On loud music it takes the whole boost away. `audio`'s
  `hold_back` is the same band as an effect of its own, for whoever wants it.
- **A limiter behind the enhancer.** It would hide the 15 dB, cost delay and change the
  sound just where the music is loud.
- **The patent's treble path, made stronger.** It shares the bass boost's feedback, so the
  bass went down by 0.2 to 0.25 dB for only 4.4 dB of treble. Stronger was not tried.
- **Knobs in decibels.** The knob does more than a level: the top slides from 68 to 23 Hz
  while it rises. A number of decibels names a pitch that is right at one place only.

## Decision

- **1. The circuit is Figure 3 of US20090290728A1**, without its output capacitor, and the
  bass knob is the one resistance that moves: 510 ohms and 312.5 more for each of 32
  steps. One set of parts gives all six measured curves, 0.16 dB apart at most, and the
  filters at 44.1 to 192 kHz are as near. That a resistance in equal steps does this is a
  strong sign that the unit has this circuit. The parts are standard values near the best
  fit, and no statement about what is inside.
- **2. `{.bass, .treble}`, both from 0 to 1.** `bass` doubles the step with each fifth, so
  0.2, 0.4, 0.6, 0.8 and 1 are the steps 2, 4, 8, 16 and 32, and equal turns sound alike.
  Below 0.2 the plain sound is mixed in, until at 0 it is alone, bit for bit: the unit's
  own step 1 is nearly flat, and "nothing" should be nothing.
- **3. `yellow`, `orange` and `red`** are the steps 8, 16 and 32, after the colors of the
  unit's light. `yellow` is the default.
- **4. `treble` is 0 unless asked for**, since the measured unit has no such knob. At 1
  its top is as high as the bass at 1, 14.9 dB against 1 kHz, at every rate. The owner
  (2026-12-26), on hearing that the patent's Figure 15 ends at 4.4 dB: "set the same peak
  limit for treble as bass." So the hill is our own design and a section of its own, which
  leaves the bass on its curve within 0.2 dB. It keeps the figure's top that goes from 7
  to 17 kHz with the knob, and equal turns are equal steps in decibels. Its width is the
  most that keeps those 0.2 dB: a wider one would be heard more, as at 10 kHz a treble of
  1 gives 8.4 dB (44.1 kHz).
- **5. The middle stays.** 1 kHz is as loud as it was at every setting.
- **6. `room(enhancer)`** says how many decibels the loudest pitch goes up: 8.6, 12.0 and
  14.9 for the three, and 14.9 for a treble of 1. It is a plain function, so that a
  program can turn the sound down before anything plays. The enhancer itself turns nothing
  down and cuts nothing.
- **7. `hold`, `range` and `knobs_for` are gone**; `filters_for` is `prepare`, which now
  gives three filters with the middle kept.
- **8. The two programs make the room themselves.** The Windows effect turns the sound
  down by `room` always, and its texts say that all but the bass gets softer; decision
  0254 item 10 left a loud bass to Windows' limiter, which took the boost away again. The
  WAV program does it with `room = on`, as its settings file has it.
- **9. It is called by what it is:** Contour, with the measured frequency response of one
  ZO2 2.3, inspired by DigiZoid's SmartVektor. It is no emulation, and not "the ZO's
  sound": distortion, noise, a gain that follows the level, and the phase were never
  measured.

## What the granted patent says besides

The grant (US8787598B2) speaks of time and of gain where the application shows curves:

- **Time offsets.** The circuit makes them by itself. With `red` at 48 kHz a steady 20 Hz
  comes out 2.6 ms early, 40 Hz 1.1 ms, 60 Hz 1.4 ms and 100 Hz 1.15 ms late. That is
  computed from the circuit; the unit's own phase is unmeasured. Nothing is added for it.
- **"Threshold gain" of the damping, and "non-linear dynamic gain".** Both follow, in the
  figures, from fixed parts and from where the knob stands: what a pitch gains is not in
  proportion to the turn, and differs from pitch to pitch. No part of the circuit listens
  to the level of the music, and nothing here does.

## Consequences

- The boost is what the owner asked for, and no longer fits into a full-scale recording
  without turning it down. Two loud songs went over by 7.6 to 12.7 dB; the worst signal
  that can be constructed needs 13.8, 16.8 and 19.4 dB.
- A chain's `strength` mixes the plain sound in, so half of it on `red` is not `orange`:
  the hill gets lower and does not slide. The guide says that Contour's knob is `bass`.
- With the treble at 1, the bass is up to 0.2 dB lower against 1 kHz, where the treble's
  hill has its foot. All else gets 14.9 dB softer in a program that makes the room, though
  much of what is gained lies where many people hear little.
- Below 15 Hz, between the measured steps and in its phase, the curve is the circuit's and
  not a measurement.
- We revisit when the owner's units are measured on a loopback (13d): the points are data
  (`libraries/media/contour/tests/zo2_measured.inc`, written by
  `research/projects/smartvektor/zo_trace.py`), and `zo_fit.py` there runs again on better
  ones. A gain that depends on the level would be a decision of its own.

## Evidence

- The fit and its worst errors: `research/projects/smartvektor-hardware.md`. The filters
  against a second computation of 100 digits, from the impedances of the parts: 2.2e-11 at
  most, at four rates (`contour_test`).
- **Two loud songs** of 60 s through `contour_wav`, 2026-12-26, against the versions that
  the owner liked: the levels of each third of an octave from 20 Hz to 20 kHz, relative to
  1 kHz, are within 0.22 dB for the three settings. One is not: one song at 25 Hz with
  `red`, where ours is 14.85 dB, as the curve is, and the other file 14.16.
- Beside an ordinary peak at 60 Hz of 10.7 dB, `orange` gives 9.0 dB more at 20 Hz, 6.9 at
  30, and 2.2 at 120 and 200 Hz.
- A stereo chain with only this effect has 656 bytes. It had 2,448 with `hold`.
- **In Windows' engine**, 2026-12-26, in the virtual machine of decision 0254: how many dB
  softer a tone is than without Contour, each as computed from the curves and the room.

  | bass, treble | 30 Hz | 60 Hz | 1 kHz | 10 kHz |
  |---|---|---|---|---|
  | 0.6, 0 (yellow) | 0.09 | 0.40 | 8.57 | 8.90 |
  | 0.8, 0 (orange) | 0.00 | 1.35 | 12.01 | 12.37 |
  | 1, 0 (red) | 0.23 | 2.80 | 14.91 | 15.27 |
  | 1, 1 | 0.23 | 2.80 | 14.73 | 6.67 |
  | 0, 0 | 0.00 | 0.00 | 0.00 | 0.00 |

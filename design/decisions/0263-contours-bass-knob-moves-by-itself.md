# 0263: Contour's bass knob moves by itself with each blow

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-26)
- Date: 2026-12-26
- Phase: 13d (section 5)
- Governs: `examples/contour-wav/`, `examples/contour-windows/`, `examples/website/page/`,
  `libraries/media/contour/`, `libraries/media/contour/include/vtr/contour/moving.hpp`

## Context

The owner asked for "an even cooler bass boost", without added overtones or noise. They
heard three trials on two songs, each beside the same amount of bass held still: "deeper
as it rings and deeper as it hits are both interesting", then "it gets less exciting when
held still. build the knob" (2026-12-26). Of the knob as built: "i like the knob and Still is
the right place to start." (2026-12-26).

Decision 0260 made `contour::enhancer`, whose bass knob stands where it was set. It said
that a gain that depends on the level would be a decision of its own: this is that one.

## Alternatives

- **A third field of `enhancer`.** A program that never moves the knob would carry the
  state and the code of it. A type of its own costs such a program nothing.
- **All three bass filters designed again as the knob moves.** The sound of 0 would be the
  same, and each step would design more. One filter in front, which is flat at rest, does
  the same.
- **Other forms of the moving filter**, by what they add above 500 Hz to a held low note
  while the knob goes its real way (44.1 kHz, dB of the note):

  | form | 20 Hz | 40 Hz | 60 Hz | 100 Hz |
  |---|---|---|---|---|
  | state variable | -66 | -72 | -75 | -77 |
  | direct form 2, transposed | -94 | -93 | -93 | -81 |
  | direct form 1 | -120 | -113 | -107 | -83 |

- **The listening page's program as it was**, a state-variable form. It is what the
  table's first line shows.
- **Coefficients in `float`.** See item 4.
- **One level for each place of the knob** on the website. The music would get softer as
  somebody turns it, and what is softer seems worse.

## Decision

- **1. `contour::moving{.bass, .treble, .movement}`**, in a header of its own. `movement`
  goes from -1, deeper as it hits, over 0, still, to 1, deeper as it rings. At 0 it is
  `enhancer`, bit for bit.
- **2. How far.** The knob rests at `bass` and goes up to 0.7 turns deeper, and to 1.5 at
  most: beyond its stop the circuit goes on, with little more to give. Half of `movement`
  is half the way. Below a bass of 0.2 the way shrinks with it, and with no bass nothing
  moves.
- **3. One filter in series with the whole signal**, in front of the three of `enhancer`:
  what the bass circuit gives at the place of now, over what it gives at rest. 1 kHz stays
  as loud. All channels get the same filter, moved by the loudest one, so that nothing
  wanders from one ear to the other.
- **4. Direct form 1, with coefficients that glide** from frame to frame between 8000
  steps a second, in binary64. The filters of all places have feedback coefficients on one
  straight line, so a filter between two of them is one of them, too. For all of them
  V = y² + 0.0268·y·v + 0.00058·v² shrinks with every frame, where v is the change of y in
  a second, so the filter is stable however fast the knob is thrown about. The slowest
  that it shrinks, as a factor for a frame:

  | rate | 10 kHz | 44.1 kHz | 48 kHz | 96 kHz | 192 kHz |
  |---|---|---|---|---|---|
  | 1 minus | 1.27e-3 | 2.88e-4 | 2.65e-4 | 1.32e-4 | 6.62e-5 |

  Rounded to `float`, the coefficients keep this up to 96 kHz (1 minus 2.9e-5) and lose it
  at 192 kHz (1 plus 7.4e-5): hence binary64. The gliding costs five additions a frame and
  makes what the steps add 10 to 30 dB less.
- **5. `room` counts the movement**, with 1 dB more as it hits: while the knob closes up,
  a steady tone gets up to 0.74 dB above the curve of either end. `room_for_any_movement`
  is one gain for the whole travel, for a program in which somebody turns the knob: the
  voices then stay as loud.
- **6. The bass knob turned while it moves** lets the movement rest first, until the three
  filters have settled. Otherwise both moved at once, with peaks of 23 dB.
- **7. The website's page has one level for each file**, for all places of `bass` and
  `movement`, so a turn changes nothing at 1 kHz. The page is about 3 dB softer for it.
  Three workers find it, a round each. The two demo songs bring theirs along.

## Consequences

- A program with `movement` at an end takes about three times the time of `enhancer`, and
  on a target without doubles in hardware the filters' arithmetic doubles.
- At `red` little deeper is left: 2.5 dB more at 30 Hz, against 5.2 at `orange` and 8.2 at
  `yellow`.
- The movement answers to the level: at a peak of -48 dB it still goes its whole way, and
  at -88 dB it does not move.
- `contour_wav` takes 32 channels at most with a movement.
- `contour-windows` has it as its third knob, and `room` for the setting of now: 10 dB for
  any movement would make the voices of a listener who never turns it that much softer.
  So there a turn makes the sound softer or louder, and `contour status` says by how much.

## Evidence

- `contour_moving_test`: rest bit for bit, blocks of any size, the proof's numbers at each
  rate, tones that click, `room` against tones at each place, and the program that the
  owner heard as a reference. Its mutants are in the library's `tests/mutations.json`.
- **Against the listening page**, 40 s of each song at `orange`: the difference is 23 dB
  (hits) and 28 dB (rings) below the sound. The page's own path of the knob, sent through
  this filter, is as far away: so the filter's form makes the difference, not where the
  knob is. It is not shown to be phase alone. The level of the bass is 0.02 dB apart in
  the median and 0.26 dB for 99 % of the time.
- **The level of a 60 s file** in the browser, on a loaded machine: known after 0.43 s,
  against 0.22 s before there was a movement, and 0.85 s with one worker. The demo songs
  wait for nothing.

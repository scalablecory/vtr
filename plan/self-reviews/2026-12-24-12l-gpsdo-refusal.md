# Self-review: gpsdo refused a healthy receiver, and the numbers of batch 8

## 1. Header

- 2026-12-24. Two things after phase 12l's batch 8 (`2026-12-23-12l-time.md` is that
  batch's own review): every number of the ten guides seen by their author, and the defect
  that a reader found, a good receiver refused one to eight times a day (phase 13e;
  decision 0032's amendment).
- Branch `gpsdo-refusal`, last commit f55965f0c, merged into `hyperv` with batch 5's
  pilot. After it a fresh reader found a missing hazard and five numbers with no source;
  both are repaired on `dns-defects`.

## 2. Process

- The threshold was chosen on one set of seeds and checked on others (5,996 simulated
  days, 31 refusals). That was right: it gave one number to quote, and it took minutes.
- The lasting error came late. The first sweep had independent errors only, as the test of
  the library has. A real receiver's errors last, and with them no threshold helps. It
  should have been the first question, since the defect was reported about a real use.
- I read the guide's text after the change for what had become false, and not for what had
  become necessary. The new default rests on `measurement_variance` being right. I
  measured what 10% and 20% too small do, put it into the decision, and told no user.

## 3. Inefficiency

- The mutation spec refused to run because two older entries no longer built under GCC,
  and I learned it after the gate, at the end of a six-minute job: a second run of three
  minutes. `mutate.py --spec F --check --compile` takes seconds and belongs right after
  the first edit of a file that a spec quotes.
- Two contexts ended during the work, one in the middle of a merge. The lead's messages
  arrived in groups of calls that then had not run.

## 4. Rework

- Two draws from one generator in one argument list, twice (four in a `printf`): GCC and
  Clang order them differently, and the outputs differ. I had met it before in the same
  batch. Cause: it compiles without a warning in both.
- The figures in `clocksim`'s comments and `tests/README.md` were stale before my change
  (18.5 ns with either threshold). I found out only because I measured both sides.
- "usually 44 ns", "some 4 us in a day", "within 2 ns" and "190 ns" stood in the guide
  after the pass whose purpose was that no number stands there without a source. My
  programs had printed them, so I had "seen them come out", but no reader can. The rule
  that works is the lead's later one: a number is held by a tested output or by the README
  with its conditions, or it goes.

## 5. The work product

- `cusum_h` of 15 in one place is better than 8 in the library and 15 in the firmware.
  That the firmware had overridden the default was the sign that the default was wrong,
  and nobody had read it so.
- The user still has to know two numbers of the receiver (the variance and the lasting
  error). `gpsdo_learn` shows how to learn the first. Nothing learns the second. That is
  worth an item in 12m, not work now.

## 6. Scripts and tools

- A check that a guide's numbers occur in one of its outputs, in its README, or in its
  code blocks: `usage.py numbers COMPONENT`, which prints the sentences whose numbers
  occur in none. It would have found the five, and the readers' ones in batch 8. Prose has
  numbers that are arithmetic, so it lists and does not fail.
- `mutate.py --spec F --check --compile` in `check.py precheck NAME` for the component's
  own spec would have shown the two broken entries in the first minute.

## 7. Instructions

- `.claude/rules/tests.md` says "Sequence fixture calls that change counters or protocol
  state before combining their results". It speaks of `+`. Arguments of one call are the
  commoner case, and random draws the commoner state.
- "A guide prints no number that its author has not seen come out" (the lead's message)
  let me keep five numbers that only I had seen.

## 8. Recommendations

- rule (`tests.md`): the sequencing bullet names function arguments and random draws.
- script (`usage.py`): `numbers COMPONENT`, as above.
- script (`check.py precheck`): compile the mutants of the component's own spec.
- rule (`.claude/rules/`, for guides): a number is held by a tested output or by the
  README with its conditions, or it goes.
- rule (decisions, or `readme.md`): what an amendment measures as a way to get it wrong is
  a README hazard in the same commit.
- code (12m, `gpsdo`): learn the lasting error of a receiver as its noise is learned.

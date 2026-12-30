# Self-review: the cores of an image share a card by count

- **Date:** 2026-12-30. **Task:** phase 12r, the repairs after HTTP/3 on every core of an
  image: core 0's part of a full card, the end, Windows' UDP port, and the reader's looks
  at them (decision 0289 item 31). Branch `worktree-agent-a41926b9af0c985f1`.
- **Merged:** 9552597da as 14030e134.
- **The lead's notes:** no conflicts, no repairs. Ten tests on linux-clang, three on
  windows-clang, seven images and the showcase's numbers passed after it. The reader's
  last look found nothing to repair, and one gap: more places than are counted was tried
  with datagrams at one pass length. It has TCP and three lengths now.

## Process: from the first repair to the division by count

The same place failed three times: core 0 starved, core 0 starved again in another way,
then the others did. Each repair was right for the case that had been shown. What would
have led to the count after the first:

- **The question.** I asked "how does core 0 get the next place?" and answered with a
  turn. The question was "how much may each side have?". A turn depends on when the other
  side comes back, and TCP comes back after a pause that doubles. A share does not. The
  sign was there in the first repair: it needed a flag, then a pause of 2 ms, then a rule
  for who clears the flag. Three states for one place is a sum that nobody keeps.
- **A model with both sides greedy, before the repair.** My tests had the side that had
  starved, and asked whether it got its part. None asked what the other side had left. The
  reader's grid (both always want more, passes of 2 us to 1 ms, both counts printed) took
  a minute to run and showed the third fault at once. It is short enough to be written
  first.
- **One place at a time.** My card freed 64 places in a pass, so there was always one for
  each side. The faults lie where about one comes free in a pass. That is the case to
  begin with when several want one thing.
- **I did not look whether counting was cheap.** I took it for granted that whose place
  comes free would need a byte for each descriptor in each driver. The ring's order tells
  it, with one bit and two getters. Twenty minutes of looking, which the lead then asked
  for, settled what two rounds had gone around.

## Rework

- **The new header did not compile for 32 bits** (a bit of a 64-bit word into a `size_t`).
  The rule says to build such a preset at the first build. I built images, two compilers
  and ASan, and precheck found it four commits later.
- **Two old mutants survived the new code.** The whole machine's test let a connection
  pass that was not told of its free places: 2,070 frames, with a bound of 2,000 and 2,583
  in a good run. I had set the bound without knowing what the fault gives. And the last
  frame at the end no longer waited where the old test looked. Both would have shown at
  once if the old entries had run right after the change, before the commit went to the
  reader.
- **The test of the end hung with its mutant.** The reader found that; a bound of the
  test's own belongs in the first version of any test of a bound.
- **More places than are counted** shut core 0 out. The constant 4,096 stood in the header
  with a sentence about the largest ring, and nobody had asked what an option allows.

## Inefficiency

- **`check.py done` ran three times,** 21 s over its ten minutes in all. The first run
  failed only since `VTR_CURL_H3` was not set, which cost most of the budget: an example
  that skips for want of a curl counts as failed there.
- **The measurement on the image** nearly gave a false finding. Two turns showed 30 % less
  after the change, while the load tool stood in line for a processor. Ten turns showed no
  difference. It also could not answer its question: QEMU's card sends a tenth of the
  frames at which the limit acts. Counting the frames first would have said so before any
  turn.
- **I ran `conformance.py` without `VTR_BENCH`,** in the folder that all share, while
  another worker measured there. The brief had said to use one of my own.

## The work product

The division is small (one header of 70 lines) and has no clock in it. What is left: a
frame of the others waits up to 1 ms while core 0 sleeps, since an e1000e does not wake it
for a sent frame. That is an item of phase 16 with the model's numbers.

## Recommendations

1. **rule (tests):** a test of who gets a scarce thing has every side greedy, checks each
   side's part and longest wait, and begins with one place coming free at a time.
2. **agent:** a second flag or pause for the same place is the sign to ask "how much may
   each have?" before the repair. (The rule "divide by count" says what to do; this says
   when to see it.)
3. **rule (tests):** the bound of a test that proves a gain is written with both numbers
   beside it, with the feature and without.
4. **script:** `check.py done` treats a skip of an example's program as a skip and not as
   a failure, or names the variable to set before it starts.
5. **script:** `conformance.py` and `suite.py` say which data folder they use, and that
   another program has it, when `VTR_BENCH` is not set.
6. **prompt:** when a reader comes back with a second finding at one place, the brief asks
   for the shape first, as message 11 did.

# Self-review: the burst's bound, `exp2_seconds`, and a clock read not worth skipping

## 1. Header

- 2026-12-23. `plan/phase-13-precision-time.md`, "The full client's clock after an early
  loss", and WR-C10 (`plan/phase-12h-showcase-performance.md`). Branch `speed`, from
  8e7a2554a. Follows `2026-12-23-13-ntp-burst.md`. Written before the merge.
- The lead's notes: 8 requests a poll interval at most, none after RATE; an amendment to
  decision 0056; win `full_client::handle` back if it costs no clarity.

## 2. Process

- The bound was my own claim, in the header, the matrix row, the README and my report:
  8 requests in all. It was false. The answer to a burst's last request started another
  burst at once, and a server answering one request in eight drew 15 in 64 s. I found it
  only when I had to extend the rule. I had printed "375 in an hour" and "one per 9.6 s"
  without dividing: 8 every 78 s is 369 at most.
- The test that would have shown it counts requests in every window of 64 s over nine
  kinds of server. It took twenty lines. A bound that is claimed needs a test that
  measures that bound, not a neighbouring number.
- For WR-C10 I wrote the change, a test, a mutant and a benchmark before asking how often
  the timer heap is empty. The count (3 of 387,351 passes) took one probe and would have
  ended the item at once.

## 3. Inefficiency

- `ntp-rate-kiss.patch` had to be made again, because this change touches the paragraph
  and the spec it edits. A patch waiting for someone else costs its author at every later
  change to the same files.

## 4. Rework

- One mutant did not build: a `static_assert` in its own test. `.claude/rules/tests.md`
  says so; I wrote it anyway.
- `handle`'s growth was reported as "not looked into". One look at the disassembly gave the
  cause: two unrolled loops, inlined with `interval` at a second place. The function
  computes 2^p, which is an exponent field.

## 5. The work product

- Network up at 13 s went from 20 s to 82 s. That is the price of the bound, and is said
  in the plan.
- The three burst counters and the new flag still want to be one "next request at" with a
  budget for the interval. Not now.

## 6. Scripts and tools

- Twice I linked a test against another revision of one header by hand, with this tree's
  test: `insn.py --base-rev` and `check.py build --at` take the whole old tree, whose test
  or benchmark lacks the new case. A mode `check.py build --at REV --only-headers DIR`
  would give "before" numbers for a case written today.

## 7. Instructions

- `plan.md`'s "a decision not to do a planned item is the owner's" and the lead's "'this
  made no difference' is a good result: record it and revert" meet in WR-C10. I left the
  item open with its numbers.

## 8. Recommendations

- rule (`tests.md`): a claimed bound over time is tested in a sliding window.
- agent: "Before a change that saves work in a special case, count how often the case
  comes up in a composition."
- script: headers of another revision under this tree's test, as above.

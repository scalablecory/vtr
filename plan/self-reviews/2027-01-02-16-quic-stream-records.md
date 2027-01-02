# Self-review: QUIC's and HTTP/3's streams from a pool

2027-01-02, phase 16, the item in `plan/adhoc/phase-16-receiving.md`. Delivered at
144aee59d; a reader found six holes before the merge, all repaired on the same branch.

1. **Process.** The table of walks came before the code, and it asked how long a walk is.
   It did not ask how many times one packet buys it. Five of the six holes are answers to
   the second question. It stands over the table now.
2. **Inefficiency.** `done` ran before the 88 entries without a verdict had: it found
   three survivors at its end, and two of them led to a fault, so http3's tests ran again
   on four presets. They should have run beside their tests, 25 at a time.
3. **Rework.** I wrote "a turn that sends nothing asks nobody" from reading the code. It
   was false: a woken flush asked for the next look. Only mutants that lived said so. A
   count of the timers armed, one short case, would have on the first day.
4. **Rework.** Credit "100 more than it has opened" counted streams that no frame had
   named. The old limit of 100 had hidden that open and used are two things.
5. **The work product.** `works_for` is a call that HTTP/3 must not forget, in two places.
   A handle that gives the place back when it is destroyed would be safer; not worth it
   now.
6. **Tools.** My filter for failures had no "panic" in it, and a case that panicked on the
   old code looked green. `check.py test` could print a panic as its first line.
7. **Recommendations.** Rule (`code.md`, the line on limits that are removed): add "and
   how many times does one packet of the peer's buy it". Agent file: entries without a
   verdict run before `done`, not in it. Code: a fuzz start without the handshake, as the
   plan has.

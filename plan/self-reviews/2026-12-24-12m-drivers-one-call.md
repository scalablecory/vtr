# Self-review: driver-apis, devices that start in one call

## 1. Header

- Date: 2026-12-24. Plan: 12m batch 15, decision 0246, steps 1 to 6. Branch `driver-apis`.
  Steps 1 and 2 were merged as 4b8a162f2 from 1c3cd3689; steps 3 to 6 end at 1b203434c,
  which the lead has merged on top of the time and storage batches.
- The lead's notes: conflicts in the probe's lists in `CMakeLists.txt`, async-io's
  CHANGELOG and generated files. One fix in the merge, near this work:
  `riscv/interrupt_hook.hpp` read `mcause` in a way that Clang does not compile on
  linux-aarch64. The check round had not been reported when this was written.

## 2. Process

- **The target programs before the code were worth it.** They showed what a reader would
  have to write, and the lead's amendments changed the design while it was text.
- **The failure cases found the defects, not the working ones.** The rule in the models
  "no device has the bus when its memory is given back" found one in `e1000::card`, but
  only at the end, when the rule reached that model. Such rules belong into every model
  before the first driver is rewritten.
- **GCC was built late.** Several headers compiled with Clang for hours before GCC saw
  them; it then refused `(co_await ...).bytes`. The worker brief already says to build
  both first.
- **Release failures showed late**, although the lead had asked for the step after the
  first commit. I ran it per batch of commits and not per component.

## 3. Inefficiency

- The full gates of 18 components took 2,003 s, and `deps` ran in three of the five calls.
- Two mutants spun on virtual time and had to be stopped by hand, so their verdicts were
  void. A third hung the same way at the end. A test bench on virtual time needs a bound
  on turns without progress, not only on time.
- Estimating the closing mutation selection took over three minutes by itself, and it
  answered with hours: `--skip-proven` left out nothing after a merge.

## 4. Rework

- **A model that was kinder than the chip.** The DWC2 model kept a port enabled without
  power; the xHCI model was never ready again after a pull. Each cost a hunt in the
  driver, where nothing was wrong.
- **A test that a later wake-up hid.** Four mutants of deadlines survived, because
  something else woke the program soon enough. The check that kills them asks
  `next_deadline()` itself.
- Mutation entries with a filter that matched when they ran and that `--check-spec` then
  refused, since the case names come from a macro.
- Names taken from memory: `request_stop`, `io::to_errc`.
- `keyboards::go_on` first cost 1,024 bytes of code; the footprint diff right after the
  edit found it, and it ended 96 bytes smaller.
- A blocked shell command skipped the commit that stood behind it in the same line, and
  the next commit took an old message file. One command, one purpose, for commits.

## 5. The work product

- Four objects have the same shape: `start()`, a look at the device each second, a lost
  device that ends what waits. The code is written four times. After step 7 there are
  five, which is enough to see what a shared part would be; before that it is a guess.
- `pi::board` leaves the binding of interrupts to the program, and three lines about it
  are repeated in each example (an open item in the plan: `pi::interrupts`).
- `usb::sockets` holds an exception of a taker while its hubs' tasks end. It should stay
  the only place that does.

## 6. Scripts and tools

- `mutate.py --spec F --append-to S` accepts an entry whose filter `--check-spec` refuses.
  It should check the entry before it runs it.
- `mutate.py --estimate` over many specs: one line a spec, and the total against the
  tier's limit. I made it with a loop and `tail`.
- `check.py gate` changed a file by its formatter and still ended with "all steps
  passed". It should name the files that it changed at the end; I found it by `git
  status`.
- `footprint.py diff` for several images prints every symbol. A `--summary` with the last
  line of each would have replaced my `tail`.

## 7. Instructions

- `.claude/rules/tests.md`: "A batch closes with `--since main --skip-proven`". For a
  batch over 13 specs that is hours, and the owner's limit of the tiers is minutes. The
  rule should say what to do then. I ran the entries whose code had changed since they
  were proven, and said what was left.
- The worker brief asks for the release step after the first commit of each component, and
  names no command that takes several. `gate A,B,C --only release` does.

## 8. Recommendations

- [rule] `tests.md`: a deadline is tested by asking for it, not only by what wakes up.
- [rule] `drivers.md`: a model records DMA and memory order breaks from its first version.
- [rule] `tests.md`: what closes a batch whose selection does not fit the tier.
- [script] `mutate.py`: check an entry's filter before the run; a total for `--estimate`.
- [script] `check.py gate`: name the files that its formatter changed.
- [code] After step 7: look at the five one-call objects for a shared part.

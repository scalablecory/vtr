# Self-review: drivers-again

## Header

2026-12-24. The six open sub-items of 13f, "Drivers called a second time": `e1000`, `nvme`,
`designware`, `rp1`, `bcm2835`, `rp2350`. Branch `drivers-again` at 62ba4e9c1, merged as
75c53481f. Lead's notes: no conflicts, no fixes; the refused restart that never completed was
worth more than the item.

## Process

- The rule for the four with a transfer running came from their siblings (`axi_dmac::start`,
  the I²S controller, `rp1`'s PWM), read before any code. That settled it in one look.
- The better defects were one step past the filed ones. "What happens to a device bound
  before a refused restart?" found the SPI transfer that never ends. The filed items asked
  only about a transfer in flight. Ask both of every restart from the start.
- Reading `windows`, `x86_64`, `cortex_m` and `uefi` came last, though it needs no build. It
  would have filled the time of the builds and the gate.

## Inefficiency

- 21 mutation entries were written in one batch after the code, not each with its test. One
  survived (`nvme`'s stale address behind a length of 0). Written with its test, it would have
  shown at once that the line is a second guard.
- `ci.sh deps` ran three times: in the gate, alone, and after the last merge (about 70 s
  each). The one alone bought nothing.

## Rework

- The commit of a merge was refused because a hook stops the whole command, the `git add`
  in front included. `plan.py resolve` then saw an unmerged phase file. The resolve and the
  commit belong in two commands.
- The precheck's release step wanted "Usage guide unchanged: <why>" in three CHANGELOGs,
  after the documents were committed. Running it before that commit costs 15 s.

## The work product

- `rp1_bench` read +0 because it holds only `rp1`'s pins: `nm`, run after the report, finds
  no ADC or PWM block in it. So the bytes of `rp1`'s change are not measured. The rule says
  to `nm` a program first. `rp1_adc_test` would have been the honest program.
- `rp1`'s I²C, SPI and I²S wrappers refuse some restarts (no known clock) before they reach
  the controller, which then stays started. No defect was shown; nobody has looked at what a
  bound device does then.
- `rp2350/spi.hpp` is at its 400 lines. Its next change starts with a split.

## Report

- The report first gave 12 new cases, then corrected itself to 13 in the next line, with a
  parenthesis about PWM that says nothing. The number is 13. It was written without going
  back to the first line. A report is read once more, whole, before it is sent.
- It did not say that windows-clang could have been checked by the lead's merge order; it
  said only that I had not built it.

## Instructions

- "Rerun `check.py test --like NAME` for each component" repeats what the gate's own test
  steps do on the same presets. It is needed only when the gate ran in part.

## Recommendations

- agent: for each call that can be refused after a success, test an object bound before it.
- agent: a footprint row names the changed symbol that the program holds, or is left out.
- script: `check.py precheck` before the documents' commit; its usage finding is the one
  that comes late.
- hook: `no_conflict_markers.py` could say that the `git add` in the same command did not
  run either.

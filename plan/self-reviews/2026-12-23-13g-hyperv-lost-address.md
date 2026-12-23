# Self-review: Hyper-V batch 13, connections that end with their address, and a wrong record

## Header

- Date: 2026-12-23. Task: batch 13 of phase 13g (M9): IPv4 connections that stayed open
  when their address ended, and a disk that grows while it is attached.
- Plan item: `plan/phase-13g-virtual-machines.md`, the Hyper-V compositions and StorVSC.
- Branch: `hyperv`, not merged to main when this was written. The PC's lead accepted the
  batch at c6dc39d27. A trial merge with `windows` (31a6404d6) conflicted only in
  `PLAN.md`, and all nine patches applied on the result.

## Process

- The order was right for the disk: the demo was changed by four lines and the real host
  asked before any driver code was written. The first plan was a new call that reads the
  capacity again; it would have been code for a fault that does not exist.
- The wrong record came from me, a day earlier. "The host said nothing" was written from a
  log of a program that had no line for what the host said: `changed()` was not printed.
  The absence of a line was taken for the absence of an event.
- For the connections, the wish in the brief (keep them when the same address comes
  straight back) was checked against what `dhcp` does before it was built. It never comes
  straight back: there are at least 4 s of probes. That made the design one rule.

## Inefficiency

- `footprint.py diff` was called without `--symbols` for two images. It refuses that, and
  the refusal was seen only after the whole chain of commands had run.
- `linux-clang`, `linux-gcc` and `linux-asan` were run one after the other in the
  foreground. It took under a minute here because the objects were warm.
- Clang-tidy runs over all 445 files in each gate that includes `lint`: three gates, about
  115 s each, for the same tree. One `lint` would have done.

## Rework

- The first rule in `next_hop` came after `on_link`. An interface without an address has a
  prefix of 0, so every peer was on the link. A test found it.
- The header's comments grew past the size limit of `stack.hpp` by three lines, and the
  text went to the README, where it is better.
- Three mutation entries quoted lines that had moved; the format step named them.

## The work product

- `configure` now has one rule for an address that ends, whoever ends it. `lose_address`
  still aborts by itself first, so that its resets leave. That is right, and it is the one
  place where the order matters without the code saying so by its shape.
- `configure({})` now also closes what an orderly stop leaves open. No composition minded,
  but none was written to say so.

## Scripts and tools

- `hv_run.py` prints Hyper-V's own log after each run, some 20 lines that no run has
  needed since the first. A flag that leaves it out unless the run failed would save them.
- `footprint.py diff --base` without `--symbols` could imply it.

## Instructions

- The brief's "decide what a connection sees" left the decision here and asked for the
  reason, which is the form that worked best in this phase.
- `.claude/rules/drivers.md` asks to record what hardware does. It does not say that a
  record of something not seen has to name what would have shown it.

## Recommendations

- rule (`drivers.md`): a record that says "the device did not say X" names the line or the
  counter that would have shown X.
- script: `hv_run.py`, Hyper-V's log only when a run fails or with a flag.
- script: `check.py gate A,B,C`, one `lint` for several components.
- code: none now.

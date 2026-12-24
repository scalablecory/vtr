# Self-review: cpu-defects

## Header

2026-12-24. The defects that the CPU guides (12l batch 14) found in `cortex_m`, `arm`, `rp1`
and `bcm2835`, filed in 12m. Branch `cpu-defects`, merged as 56c7063df (the guides'
corrections) and ac768472f (the code). Lead's notes: no conflicts and no fixes at the second
merge; the first broke the hosted whole-tree builds (db8e540b7). The lead keeps one hazard
in view: a device served by a coroutine brings one interrupt with nothing to serve, so no
driver may count interrupts as events.

## Process

- The board came before the test, and should have come before the design. `mps2-an505`'s
  eight lines reached no device, so nothing on it could hold a line. I found that after the
  handler was changed. Ask first: which device on this board can show the defect?
- The two register-model defects (`rp1`, `bcm2835`) went quickly because `present()` and
  `level()` were added first, so that the new cases compiled and failed for the right reason.
- The watchdog case could not fail first: the old function returned nothing. A case that
  only reads `watchdog_left_ms()` would have failed on the old code. I did not think of it.

## Inefficiency

- One background script stopped short: a lint failure (`value-call`) in its first step made
  its later steps pointless. I stopped it and began again, about two minutes.
- `ci.sh deps` ran twice within two minutes, alone and in the gate (77 s and 69 s).

## Rework

- **`cortex_m_meter` reached main without a hosted build.** I wrote the example with
  `interrupt_hook.hpp` and registered it in the block that the hosted presets share. I built
  it for qemu-cortex-m alone, and booted it. On the hosted presets I ran only the barrier
  tests, which the same commit touched. The gate ran as `--only release,lint`, and that
  passed: tidy did not refuse the header, and nothing in those steps assembles the example.
  My report named the steps and not what they leave out. One command would have shown it:
  `check.py test --like cortex_m -p linux-gcc`, about 10 s.
- `usage.py status` failed for two components after I had committed: their 12m items lacked
  a reason for a point. It costs a second and belongs before the commit.
- I told the lead 17 entries were killed outside the closing run; it was 21. I had counted
  from memory.

## The work product

- `enable_line` can be forgotten, and then the line is silent for good. `wait` should open
  it, on every machine. It is a friction in 12m, not built.
- `rp1` turns a disarm into `fault` in an awaiter of its own, since `gpio::edge_latch` can end
  a wait only as disarmed. With a claim on `gpio`, an `end(error)` in the latch would be
  smaller and would serve other banks behind a bus.

## Scripts and tools

- `check.py gate --only release,lint` could say which presets registered an example that no
  step built. It would have caught the meter.
- `mutate.py --since` selected 93 entries for 26 new or changed ones. The lead had to say
  that only those count; `--only branch` selects them.

## Instructions

- The brief for workers says that a changed library header "builds on both compilers at its
  first build". It does not say so for an example, whose registration decides its presets.

## Recommendations

- agent: a new example or test is built on every preset that its CMake condition admits, in
  the commit that adds it.
- agent: a report that ran part of a gate says what the missing steps would have built.
- script: `check.py gate --only` lists the targets of the component that it left unbuilt.
- code: `gpio::edge_latch::end(error)`; `wait` opens its line.

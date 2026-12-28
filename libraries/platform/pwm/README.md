# pwm

Status: experimental (0.1.0). Decisions 0088, 0243, 0274.

Names: target `vtr::pwm`, include `<vtr/pwm/...>`, namespace `vtr::pwm`.

PWM channels whose waveform (period, duty, polarity, enabled) changes only at a period
boundary, so a running output never emits a runt or stretched pulse, and an `apply()`
that completes when the new waveform is in effect. The controllers are in `hal/`
(`hal/bcm2835`, `hal/rp1`), built on this library's `update_slot`, and pass its contract
suite on their register models. [USAGE.md](USAGE.md) shows it in use.

- `waveform{period_ns, duty_ns, polarity, enabled}`, and `pulse(period, width)` and
  `duty(hertz, part)`, which make one.
- `quantize(w, clock_hz, min_ticks, max_ticks, can_invert)`: the checks and rounding of a
  counter (nearest tick; the duty at most the period); `to_ticks`, `to_ns`.
- `update_slot`, `apply_awaiter`: the requested, loaded and in-effect waveforms of one
  channel and the applies waiting on them, which every driver shares.
- `channel` (`quantize`, `apply`, `current`) and `controller` (`attach`) concepts.
- `attach_inverted(timer, index)`: a channel whose wire is turned round on its way.
- `describe(error)`: an error in words, for the person who runs the program.
- `sim::controller<Channels>`: counters, double-buffered registers, an output level to
  sample, virtual time and faults.
- `testing::run_case`: the contract suite.

Untrusted input: none.
Footprint gate: `pwm_footprint`.

## Files
- `include/vtr/pwm/pwm.hpp`: errors, `waveform`, quantization, `update_slot`,
  `apply_awaiter`, the concepts; the semantics are at its top.
- `include/vtr/pwm/say.hpp`: `pulse` and `duty`.
- `include/vtr/pwm/inverted.hpp`: `attach_inverted` and its channel, `inverted`.
- `include/vtr/pwm/sim.hpp`: the simulated controller.
- `include/vtr/pwm/testing/contract.hpp`: the contract suite.

### Applying a waveform
What `quantize` refuses, when `apply` completes (a boundary, `superseded`, a cancel that
is a request and not an undo) and how a driver's poll drives `update_slot` are in the
comment at the top of `vtr/pwm/pwm.hpp`; the errors are on `pwm::error` there. Beyond
it: a driver that calls `commit()` before its first register write need not restore
anything, and its applies are past withdrawing from there; without it a canceled apply
completes once the restore is loaded. After a load error
(`fault`) or a counter that never reaches a boundary (`timeout`) the old waveform stays.

## Ownership, cancellation, allocation
Nothing is allocated. An apply awaiter is an intrusive link in its channel's slot and a
registration in its cancel token, both removed by its destructor; nothing else is held
across `co_await`. An apply whose task is destroyed still takes effect (the hardware may
already hold it). A slot destroyed under its waiters detaches them; they are never
resumed. A channel is move-only; destroying it frees the channel and leaves the output as
it is.

## Limits and frames
Periods and duties up to 2^32 - 1 ns (4.29 s); counter clocks up to 1 GHz (the tick
arithmetic stays in 64 bits). Any number of applies may wait on one channel; each costs
its awaiter in the caller's frame. No coroutine frames of its own.

## Known hazards
- **A canceled apply may have taken effect.** If the boundary passed before the driver
  saw the cancel, the apply completes with its waveform, not `canceled`; callers must use
  the result, not assume the cancel won. With the BCM2835's and RP1's drivers it always
  takes effect once they have written the first of its registers.

## Not supported
- Capture (measuring an input's period and duty), complementary outputs with dead time,
  center-aligned counting, phase offsets between channels, serializer modes (the BCM2835
  PWM's FIFO): later, as their own concepts, if a driver needs them.
- Linux's own PWM devices (sysfs): the controllers are for programs without an operating
  system.

## Verification
- `pwm_test`: the simulated controller passes the contract suite (attach checks;
  quantization; start from disabled; taking effect at the boundary; supersede; cancel
  before, while pending, after the load and behind a loaded apply; disable to the inactive
  level; two channels; invalid requests; an injected load error), with a 100 MHz counter,
  one that takes no load back, and a 19.2 MHz one that cannot invert. It also tests
  rounding, completion at the period's end, a cancel before and after a boundary, the
  update slot stepped by hand, `next_due()`, an abandoned apply, a slot destroyed under
  its waiter and a stopped counter.
- `pwm_say_test`: `pulse` and `duty` to the nanosecond, at the ends of their range, and
  one step past each.
- `pwm_inverted_test`: turned channels pass the contract suite; the pin against the far
  end, off, a timer that cannot invert, and the errors.
- The mutation specs, killed by the three tests, are in `tests/mutations.json`, with one
  that no test can kill; the one that compile-time checks kill is in `tests/README.md`.
- `pwm_pico2_test`: the guide's fan as a program for a Pico 2, on the simulated board: it
  follows the thermometer, turns fast without one, when it is stopped and when the clocks
  do not start, and the watchdog ends a program that hangs or can set no speed.
- The examples of the usage guide run as tests, but for `examples/pwm_pi.cpp`, which is
  only compiled.

## Benchmarks
See `pwm_bench`: quantization, and an apply to its boundary through the simulated
controller. First numbers: not yet taken on a quiet machine (load 30 to 35 from other
sessions when the library landed, 2026-12-13).

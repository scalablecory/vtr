# pwm

Status: experimental (0.1.0). Decision 0088.

Names: target `vtr::pwm`, include `<vtr/pwm/...>`, namespace `vtr::pwm`.

PWM channels whose waveform (period, duty, polarity, enabled) changes only at a period
boundary, so a running output never emits a runt or stretched pulse, and an `apply()`
that completes when the new waveform is in effect. The no-OS controllers (BCM2835 PWM,
RP1 PWM) come with the phase 13f drivers, built on this library's `update_slot`, and pass
its contract suite.

- `waveform{period_ns, duty_ns, polarity, enabled}`.
- `quantize(w, clock_hz, min_ticks, max_ticks, can_invert)`: the checks and rounding of a
  counter (nearest tick; the duty at most the period); `to_ticks`, `to_ns`.
- `update_slot`, `apply_awaiter`: the requested, loaded and in-effect waveforms of one
  channel and the applies waiting on them, which every driver shares.
- `channel` (`quantize`, `apply`, `current`) and `controller` (`attach`) concepts.
- `sim::controller<Channels>`: counters, double-buffered registers, an output level to
  sample, virtual time and faults.
- `testing::run_case`: the contract suite.

Untrusted input: none
Footprint gate: `pwm_footprint`

## Files
- `include/vtr/pwm/pwm.hpp`: errors, `waveform`, quantization, `update_slot`,
  `apply_awaiter`, the concepts; the semantics are at its top.
- `include/vtr/pwm/sim.hpp`: the simulated controller.
- `include/vtr/pwm/testing/contract.hpp`: the contract suite.

## Applying a waveform
`apply(w)` quantizes `w` (`invalid_argument`: an enabled waveform with no period, or a
duty past its period; `unsupported`: out of the counter's range, or an inversion the
channel lacks; both at once, nothing changed), then makes it the channel's target. It
completes with the waveform in effect at the first period boundary after the driver
loaded it; from a disabled channel, which has no period, at once. A newer apply before
that boundary supersedes it (`superseded`; it never takes effect). A cancel restores the
waveform in effect and completes `canceled` once the restore is loaded, unless the
boundary came first, in which case it completes with the waveform: a cancel is a
request, not an undo, and the result says what happened. A load error completes it with
`fault`, and a counter that never reaches a boundary with `timeout` at the controller's
bound; in both the old waveform stays.

A driver's poll reports what the hardware did to the slot (`written()` after loading the
shadow registers, `boundary()` when they take effect, `fail(e)`) and calls `service()`
until it returns false; applies are resumed only there, never from inside `apply()`, a
cancel or an interrupt handler.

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
  the result, not assume the cancel won.

## Not supported
- Capture (measuring an input's period and duty), complementary outputs with dead time,
  center-aligned counting, phase offsets between channels, serializer modes (the BCM2835
  PWM's FIFO): later, as their own concepts, if a driver needs them.
- Linux sysfs PWM and the no-OS controllers: those are the phase 13f drivers (decision
  0088).

## Verification
- `pwm_test`: the simulated controller passes the contract suite (attach checks;
  quantization; start from disabled; taking effect at the boundary; supersede; cancel
  before and while pending; disable to the inactive level; two channels; invalid
  requests; an injected load error), with a 100 MHz counter and a 19.2 MHz one that
  cannot invert. It also tests: rounding and range at compile time; the output level and
  inversion; completion exactly at the end of the period the load was in; a cancel after
  the load restoring the old waveform; a cancel after the boundary reporting the new one;
  a newer apply superseding a loaded one; the update slot stepped by hand (a cancel
  completing only once the restore is loaded, and a boundary before the restore winning
  over the cancel); an abandoned apply taking effect; a slot destroyed under its waiter;
  a load error; a stopped counter timing out.
- Mutations (`tools/mutate.py`, 2026-12-13), each killed by `pwm_test` (the minimum
  period, by its compile-time checks): a boundary not completing the apply; a cancel not
  restoring; a cancel completing before the restore is loaded; a failure not completing
  the waiters; an abandoned apply left linked; inversion accepted where unsupported; the
  stopped clock never timing out; a disabled channel not taking a waveform at once; the
  output not inverted; two bindings of one channel.

## Benchmarks
See `pwm_bench`: quantization, and an apply to its boundary through the simulated
controller. First numbers: not yet taken on a quiet machine (load 30 to 35 from other
sessions when the library landed, 2026-12-13).

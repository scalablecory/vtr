# signal-envelope

Status: experimental (0.1.0).

Target `vtr::signal-envelope`, include `<vtr/signal_envelope/envelope.hpp>`.

Untrusted input: none
Footprint gate: `signal-envelope_footprint`

Independent one-pole power estimation and signed scalar smoothing. Preparation
uses fmath; there are no audio formats, channel policies, clocks or I/O.

`smoothing::prepare(rate, seconds)` defines tau as the time to reach 1-1/e
of a step. It stores `-expm1(-1/(rate*tau))` to retain the small update fraction.
Rate and tau must be positive and finite. A zero/overflowed product or rounded
frozen update is rejected; a sufficiently short tau has an instantaneous sampled
response. `smooth(coeff, previous, target)` returns a signed convex update.
`evaluate(coeff, power_state, input_power)` requires nonnegative finite power
and returns the candidate state without mutating the caller's object.

## Ownership

Synchronous, no retained views. Coefficient/state objects belong to the caller;
reset power with `state={}`. No allocation, exceptions, coroutines, OS APIs,
mutable globals or background work. Cancellation is returning from the call.

## Limits and frames

One double per power state; fixed coefficient/object sizes are queried with
`sizeof` and `alignof`. No variable buffers or coroutine frames. Invalid
parameters/input/state and unrepresentable preparation or output return named
errors. No floating-point mode changes; IEEE nearest rounding and gradual
underflow are assumed.

## Known hazards

The power input is already squared/linked by the caller. Squaring itself can
overflow and needs checking upstream. A short tau follows bass-cycle ripple;
this is not a transient classifier or an alias-free control signal. Signed
smoothing is defined in its supplied domain: smoothing dB and linear gain gives
different behavior.

## Not supported

Audio squaring, channel linking, peak hold, automatic timing, input history
storage, I/O and loudness measurement.

## Verification

`envelope_test` checks against independent long-double step and recurrence references,
extreme convex updates and the invalid, tiny and rounded-freeze domains. Example
`envelope_example`; benchmark `envelope_bench` (evolving power updates), 8.6 ns a
sample (2026-12-16, i7-4810MQ, linux-clang, under the lock at load 0.99 to 1.14). Per-test evidence and the
composition spec that holds this library's mutations are in `tests/README.md`.

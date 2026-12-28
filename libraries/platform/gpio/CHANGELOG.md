# Changelog: gpio

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `button::released()` waits until the button is up, from which a program makes a long
  press, a double press or a repeat (decision 0274). `pressed()` and `released()` are
  awaiters in the caller's frame: neither takes a frame of its own. Breaking for who names
  `pressed()`'s type or keeps it as a task: await it where it is made.
- `edge_callback` and `edge_awaiter::await_call`: an awaiter that is made of edge waits is
  called when one ends, in place of a coroutine. Breaking for a pin of your own: the
  `edge_input` concept now asks that `wait_edge` returns an `edge_awaiter`.
- Fixed in `button`: an edge in the moment in which the 20 ms ended was taken for rest,
  so that two short touches could count as a press. After its pin was switched off a
  button never worked again; now the next call switches the pin on.
- Breaking: a wait for an edge or a level that is stopped in the same turn in which its
  pin is disarmed, given back or fails ends with `disarmed` or `fault`, not `canceled`. So
  a wait with a limit hears that its pin is gone.
- `vtr/gpio/button.hpp`: `gpio::button`, whose `pressed()` waits for the next press of a
  button that bounces (decision 0243). Known hazard: a press is lost while nobody waits.
- A new error, `timed_out`, from `io::within`. Breaking for a `switch` over all values.
- The simulated bank has `next_due` and `advance_to`, so that `exec::run` panics when a
  task waits for a pin that nothing can move any more. Breaking for a program that gives
  the bank to `event_loop.hpp`'s `run`, which takes no simulated source: use `run.hpp`'s.
- The guide's programs are written with these, and with `exec::run`.
- `describe(error)`: what happened and what to look at, for the person who runs the
  program.
- `edge_latch::end(error)`: a driver whose hardware failed ends a wait with its own error,
  and the latch stays armed.
  Usage guide unchanged: it is for programs that use pins, and only a driver calls this.
- `USAGE.md`, the usage guide, on examples that replace the one that only called the API: a
  door's lamp, a push button that bounces, a chip's ready line with a limit, and the button
  on a Raspberry Pi 3, which QEMU boots. The README has the common sections.
- Fixed: a pin given back while a task waited for its level refused its next owner's
  `wait_level` with `busy` until the bank's next `poll()`. A settled waiter no longer counts,
  and its end leaves a new waiter's interrupt on.
- `level.hpp`: the `level_input` concept (`wait_level(level, token)`, a one-shot wait whose
  interrupt is on only while a task waits), with `level_awaiter` and `level_waiters` for
  drivers. The simulated bank's pins have it, and the contract suite has four cases for
  it, which a fixture whose pin has no `wait_level` passes without checking.

## 0.1.0

- First version (phase 13f, decision 0088): static and run-time pin indexes, `bank_bit`,
  `claims`, the digital input, output and toggle concepts, pin mux and pad concepts,
  `mmio_pin` for set/clear/level register layouts, edge interrupts as an awaitable
  (`edge_latch`, `edge_awaiter`), a simulated bank with faults, and the contract suite.
- Known hazards: edges are latched, not counted.

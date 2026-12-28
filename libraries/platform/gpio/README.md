# gpio

Status: experimental (0.1.0). Decisions 0088, 0243, 0274.

Names: target `vtr::gpio`, include `<vtr/gpio/...>`, namespace `vtr::gpio`.

GPIO as drivers and applications see it: pins named by a compile-time or run-time index,
digital input, output and toggle as separate concepts, edge interrupts as an awaitable,
and pin mux and pads as concepts of their own. It is not a controller driver: the
controller drivers in `hal/` (`hal/bcm2835`, `hal/rp1`, `hal/rp2350`) implement these
concepts, with this library's register arithmetic and contract suite.
[USAGE.md](USAGE.md) shows it in use.

- `static_index<N>` and `dynamic_index`: a static pin is an empty type whose offsets are
  constants; a run-time one is a `uint32_t` and pays for its index.
- `bank_bit<I, PinsPerWord, BitsPerPin>`: a pin's word, shift and mask in a bank.
- `claims<Count>`: each pin of a bank handed out once; `claim_static<N...>()` refuses
  out-of-range and repeated pins at compile time.
- `digital_input`, `digital_output`, `toggle_output`, `pin_mux`, `pad_control`.
- `mmio_pin<Bus, Layout, Index>`: the pin of a set/clear/level register layout (the
  BCM2835's, the RP2350's SIO); a static one's write is one store of a constant.
- `edge_input`, `edge_latch`, `edge_awaiter`: armed edges latched, awaited, coalesced.
- `level_input`, `level_awaiter`, `level_waiters`: a one-shot wait for a level.
- `button`: a push button whose contacts bounce, on any pin that has edges: waits for the
  next press, and for the button to be up.
- `describe(error)`: an error in words, for the person who runs the program.
- `sim::bank<Count>`: a simulated bank with test-driven inputs and faults.
- `testing::run_case`: the contract suite every implementation passes.

Untrusted input: none (pin levels are booleans).
Footprint gate: `gpio_footprint`.

## Files
- `include/vtr/gpio/gpio.hpp`: errors, pin indexes, `bank_bit`, `claims`, the digital,
  mux and pad concepts, `pad_config`, `mmio_pin`.
- `include/vtr/gpio/edge.hpp`: `edge`, `edge_event`, `edge_latch`, `edge_awaiter`, the
  `edge_input` concept, and `edge_callback`, which an awaiter made of edge waits has
  called in place of a coroutine.
- `include/vtr/gpio/level.hpp`: the `level_input` concept, and the awaiter and waiter list
  a driver implements it with.
- `include/vtr/gpio/button.hpp`: `button`, and `pressed_is`, its level when pressed.
- `include/vtr/gpio/sim.hpp`: the simulated bank, its pins and faults.
- `include/vtr/gpio/testing/contract.hpp`: the contract suite.

### Pins and claims
A driver claims a pin from its bank's `claims<Count>` when it hands out a handle and
releases it when the handle goes; a second claim is `in_use`, a pin past the bank
`invalid_argument`. `claim_static<N...>()` is all or nothing, and its pins are checked at
compile time (`gpio_refused_1`, `gpio_refused_2`). A claim costs one bit store when it is
made and nothing on access. The concept a pin meets is its capability: a BCM2835 pin is a
`digital_output` but not a `toggle_output` (the block has no toggle register; a
read-modify-write of GPLEV would lose a concurrent write), so code that needs a toggle
does not compile against it (`gpio_refused_3`).

`mmio_pin` is the access path drivers of set/clear/level blocks share. Over
`regs::fixed_mmio_bus<Base>` with a `static_index`, `write(true)` is `movl $mask, addr`,
one instruction, and `read()` a load, a shift and a mask; with a `dynamic_index` the word
and the mask are computed (`gpio_asm_check` checks both on GCC and Clang).

### Edges
Arming, waiting, coalescing, the errors a wait completes with, and how a driver's
interrupt handler and `poll()` deliver edges are in the comment at the top of
`vtr/gpio/edge.hpp` and on `edge_input` there. Edges that come while no task waits are
kept, so none is lost between two waits; completions come from the driver's poll, never
from the interrupt handler.

### Levels
`co_await pin.wait_level(true)` completes once the pin is seen at the level, at once when
it is there already. The level's interrupt is on only while a task waits, and the driver
turns it off before the task runs: a level that holds interrupts once, not forever. A
pulse that ended before the driver's poll leaves the wait waiting. A driver whose pins
have one status bit for both (the BCM2835) refuses edges and a level wait on one pin at
once with `unsupported`. The contract and a driver's part are in the comment at the top of
`vtr/gpio/level.hpp`.

## Ownership, cancellation, allocation
Nothing is allocated. A button's pin and timer service must outlive it, and the button
each wait for it; a wait that is destroyed lets go of the pin, the timer and the cancel
token. A pin handle holds its bank
(and its index when dynamic) and must not outlive the bank. A level awaiter is in its
bank's list, and must be destroyed before the bank; destroyed while waiting, it turns its
interrupt off. The edge awaiter is an intrusive registration in its pin's latch and in the
cancel token; its destructor removes both, so a task destroyed while waiting leaves
nothing behind and its pin's edges stay latched for the next wait. A latch destroyed under
a waiter detaches it (the waiter is never resumed and does not touch the latch). A cancel
callback only marks the waiter; the next `service()` resumes it.

## Limits and frames
`claims<Count>`: `(Count + 31) / 32` words. `edge_latch`: 16 bytes and a pointer; its
count saturates at `UINT32_MAX`. `level_waiters`: a pointer; finding a pin's waiter walks
the tasks that wait. `sim::bank<Count>`: fixed arrays of pins and latches. `wait_edge`,
`wait_level`, `button::pressed` and `button::released` are awaiters in the caller's frame,
and have none of their own.

## Known hazards
- **A press is lost while nobody waits.** `button::pressed` does not report one that came
  and went between two calls. Where each press counts, give the button a task that only
  waits. The same for a press that is over before a program that held the core comes back
  to the driver's `poll()`: no edge says when it came.
- **Edges are latched, not counted.** Two edges between polls are one observation; a
  protocol that needs every edge (a counter, a decoder) needs a counting peripheral (PWM
  capture, PIO), not GPIO edges.

## Not supported
- A level interrupt that stays on between waits.
- Open-drain emulation, glitch filters (a driver or caller's job). `button` debounces,
  with a rest of 20 ms that is not adjustable.
- Of a button: calls of their own for a long press, a double press, or a repeat while it
  is held. A program makes them of `released`, `pressed` and `io::within`, with its own
  times.
- More than one task waiting on one pin's edges, or on its level.
- A Linux GPIO character device implementation. The no-OS ones are the banks of
  `hal/bcm2835`, `hal/rp1` and `hal/rp2350` (decision 0088), which pass
  `testing/contract.hpp` on their models.

## Verification
- `gpio_test`: the simulated bank passes the contract suite with static and run-time pins
  (levels, toggle, input, rising and falling edges, edges latched before the wait, arm
  discarding older edges, not armed, one waiter, cancel while waiting and before, disarm
  while waiting, a level reached, already there, canceled and with one waiter, mux and
  pads); claims; release on handle destruction, a level wait's too, and the next owner's
  wait before the poll; abandoned and destroyed waiters; latch destroyed under a waiter; a
  wait that its driver ends, which loses no edge; a stuck line; a lost interrupt; a pulse
  before the poll; a pin without edge detection; a refused pad option changing nothing;
  contention; `mmio_pin` over a register model; `bank_bit`.
- `gpio_refused_1` to `_3`: a repeated or out-of-range static claim and a toggle on a
  layout without one do not compile; `gpio_refused_0`, the allowed uses, does.
- `gpio_asm_check`: the code generated for static and run-time pins.
- `gpio_button_test`: `button` on the simulated bank and virtual time: when a press is
  reported and how often; one too short, one with a gap, one held at the start, one that
  nobody waited for; short, long and double presses told apart by `released`, which
  returns at once at rest and not in a bounce; an edge, a disarm, a lost pin and a stop in
  the moment in which the rest ends; a stop at rest and in a bounce; each error; a wait
  destroyed while it waits; the pin's edges after it; and 300 random runs of contacts,
  against a plain count of their rests.
- The mutation specs, killed by the two tests, are in `tests/mutations.json`.
- The examples of the usage guide run as tests; `kernel_guides_raspi3b_qemu`
  (`platforms/aarch64-kernel`) boots `examples/gpio_pi.cpp` up to its wait for a button.

## Benchmarks
See `gpio_bench`: a static and a run-time pin's write through `mmio_pin`, and an edge
delivered through the latch to a waiting task. First numbers: not yet taken on a quiet
machine (load 30 to 35 from other sessions when the library landed, 2026-12-13).

# sdio

Status: experimental (0.1.0). Decision 0219.

Names: target `vtr::sdio`, include `<vtr/sdio/...>`, namespace `vtr::sdio`.

An SDIO card, such as the Wi-Fi chip of a Raspberry Pi, over a controller that can take
one: the bus starts the card, reads what it says of itself, and gives a class driver its
functions with their registers, FIFOs and interrupt. It is not a driver of any function,
and it leaves the SD memory of a combo card alone (that is `sd`'s, on a controller of its
own). It stands beside `sd` because it uses its requests and its controller concept.
[USAGE.md](USAGE.md) shows it in use.

- `start` finds the card, reads its registers and CIS chains, and sets the clock and the
  bus width. A card it cannot use ends in a throw.
- Reads and writes of any length, at one address or counting up, split into the commands
  the card can take; exactly the bytes asked for are moved.
- When a command gets no answer the bus asks the card what became of it, and repeats it
  only when that is safe for certain. It counts what it saw.
- Operations take turns in the order they asked, without a limit on how many wait.
- The card's interrupt, as a level that is waited for by a mask of functions.
- A simulated card that can disturb each command and answer, and a simulated controller.

API: `vtr/sdio/bus.hpp` (`bus`, `function_ref`, `function_config`, `card_info`,
`bus_stats`, the `host_controller` concept), `vtr/sdio/protocol.hpp` and
`vtr/sdio/cis.hpp` (`cis_reader`), both without I/O.

Start a card, enable a function, and read a frame when there is one:

```cpp
sdio::bus bus(ex, host);         // host: the board's controller, polled by the composition
(void)co_await bus.start(stop);  // throws: no card, or one the bus cannot use
auto radio = bus.function(2);
(void)co_await radio.enable({.block_size = 512}, stop);
while (const auto pending = co_await bus.wait_interrupt(1u << 2, stop)) {
  (void)co_await radio.write_byte(interrupt_status, 1); // clear the cause in the function
  auto frame = co_await radio.read(fifo, sdio::addressing::fixed, bytes, pool.try_acquire());
}
```

What is left to the caller:

- to clear an interrupt's cause in the function, before reading what it announced, so that
  what comes meanwhile raises it again;
- to notice, by a protocol of its own, that a FIFO lost or repeated something after an
  operation threw `io_failure` (see Known hazards);
- to keep operations together that belong together, such as setting a window and using it;
- any address boundary of the function's own;
- to call `start` again for a lost card, and to report `stats()`.

Untrusted input: the card's answers, registers and CIS chains, fuzzed by `sdio_card_fuzz`.
Footprint gate: `sdio_footprint`.

## Files
- `include/vtr/sdio/protocol.hpp`: the commands' arguments, the responses' fields, and the
  addresses and bits of the CCCR and the FBRs.
- `include/vtr/sdio/cis.hpp`: the reader of a CIS chain, with no I/O.
- `include/vtr/sdio/bus.hpp`: the controller concept, the bus and its functions.
- `include/vtr/sdio/detail/bus_impl.hpp`: their member functions.
- `include/vtr/sdio/testing/sim_io_card.hpp`: a simulated card, and a controller for it.
- `include/vtr/sdio/testing/detail/sim_io_card_impl.hpp`: their member functions.

## Ownership, cancellation, allocation
The executor and the controller must outlive the bus, and the bus its functions and their
operations. A lease is the bus's from the call until the operation completes; every
completion brings it back, a canceled one as it came, and a throw releases it.

A canceled operation that waits for its turn has sent nothing. One in progress stops
between two commands, because a host may not stop inside a block that it writes; a command
ends within its limit. A canceled `start` leaves the bus not started, and a canceled
`enable` disables the function again. A task that has begun an operation must not be
destroyed before it ends. A bus destroyed while an operation runs panics.

Nothing is allocated but coroutine frames: one for each operation, and under it up to
three for a read or a write, five for `enable` and six for `start`. A waiting operation is
linked through its own frame.

### Errors
- Every operation throws `state_conflict` (`closed`) for a function of an earlier
  `start`, a function that is not enabled, a bus that is not started, or a controller that
  was shut down; and `io_failure` with `not_connected` for a lost card, with `timed_out`
  when an answer or data did not come, and with `io_failure` when they came damaged or the
  card refused the command.
- `start` throws `io_failure` (`timed_out`) when no card answers or it does not become
  ready within a second, and `invalid_argument` (`unsupported`) for a card without I/O
  functions, without 3.3 V, or whose CIS lacks a mandatory tuple.
- `enable` throws `io_failure` (`timed_out`) when the function did not become ready, or
  one that was enabled before did not go off, after it has disabled it; `state_conflict`
  (`exists`) when it is enabled or another `enable` of it runs; and `invalid_argument` for
  a block size the function does not have. After a command of it failed, the function may
  still run in the card, until the bus next enables or disables one.
- Reads and writes throw `invalid_argument` for an address outside the function's 17-bit
  space, no bytes, or a lease without room. Nothing was sent then.
- `wait_interrupt` throws `state_conflict` (`exists`) while another waits, and
  `invalid_argument` for a function that is not there.
- Values: the bytes moved, a register's value, the functions pending, `canceled`.
- After a throw the bus takes the next operation (basic guarantee), but for a lost card.
  The effect of the operation that threw `io_failure` is unknown, and the bytes of a
  failed read are gone with its lease.

## Limits and frames
- One card, functions 1 to 7, default speed: at most 25 MHz. Blocks of at most 512 bytes,
  511 in a command, so one command holds the bus for at most 21 ms at 25 MHz and 4 bits.
- A command: 1 s, and a transfer its time on the bus besides. After a command without an
  answer: 3 questions; a command is sent at most 3 times. A function's readiness: what
  its CIS says, at least 1 s, or the caller's limit. A CIS: 64 tuples.
- One waiter for the interrupt. An interrupt costs one CMD52 to find the function.

### What the bus counts
`stats()` keeps, since the bus was made, what went wrong and was put right: `unanswered`,
`damaged_answers`, `questions`, `refused`, `repeats` and `late_reports`. They rise on a
bad line while every operation succeeds, so a composition should report them.
`unknown_effects`, `failed_flags`, `data_errors` and `lost_cards` count what the caller
saw as a throw.

## Known hazards
- **An `io_failure` leaves the effect unknown.** The command may have been carried out and
  only its answer lost. A register may be written, a FIFO's bytes may be gone. The bus
  does not repeat such a command, so the class driver must bring its own protocol back
  into step.
- **A write that succeeded may still have failed in the function.** A card may report
  ERROR for a function's command in the answer to that function's next one (6.12 of the
  specification). The next operation then throws for the one before it.
  So can one after a transfer whose data failed.
- **A card that is removed does not end an interrupt's wait.** Nothing asks an idle card
  anything. The wait ends once another operation finds the card gone, so a driver with
  nothing else to do reads a register now and then.
- **An interrupt whose cause is not cleared comes back at once.** It is a level. A loop
  that waits and does not clear it takes the bus and the core for itself.
- **A controller that is not polled stops every wait.** The limits end a command through
  the controller's `poll`.

## Not supported
SPI mode, high speed (50 MHz) and the 1.8 V modes, 8 data lines, blocks over 512 bytes,
transfers without an end, CMD52 during a transfer, suspend and resume, read wait,
interrupts between blocks, the asynchronous interrupt, power control, code storage areas,
the SD memory of a combo card, more than one card on a controller.

### What it is written from
The SDIO Simplified Specification 3.00. It leaves out the timing of the interrupt period
(8.1.3 to 8.1.6), the asynchronous interrupt (8.2) and parts of the abort (4.9): what this
library does there rests on the registers' descriptions. No emulator the tree uses has an
SDIO card. The one check against a card that this library's authors did not write is a
published log of a real one, an SD8686 (`sdio_logged_card_test.cpp` names it): it covers
CMD5, CMD3, CMD7, CMD52 on function 0 and both CIS chains. CMD53's data, errors and the
interrupt are not in it.

To verify on hardware:
- that a card takes I/O Abort after an error, and when no transfer runs;
- that it reports COM_CRC_ERROR in the answer to the next CMD52;
- that a card left between CMD3 and CMD7 takes CMD3 again, as `start` counts on;
- how often the interrupt is up with no function pending, and what the pause of 1 ms then
  adds to a frame's delay.

## Verification
- `sdio_protocol_test`: 12 cases. The arguments and fields against words written out by
  hand; CIS chains whole, short, damaged, endless and at the area's edges.
- `sdio_bus_test`: 33 cases. Starting a card and refusing one, enabling, registers, how
  transfers are split, turns, cancellation, the interrupt before, during and after a wait,
  and a bus destroyed too early.
- `sdio_enable_test`: 7 cases. A function enabled again, twice at once, through a start or
  after a failure; an interrupt mask whose write failed; a CIS pointer's unused bits.
- `sdio_fault_test`: 23 cases. Each of five things that can happen to a command, on a
  register that counts its writes, a FIFO and the card's own registers; R5's flags; data
  that fails or stops; lost cards; every command of a start disturbed once.
- `sdio_logged_card_test`: 2 cases. The bus starts a real card from its logged answers,
  and the simulated card answers the logged commands with the logged words.
- `sdio_card_fuzz` starts and uses a card whose registers and answers are the input: each
  operation ends, moves the bytes asked for and gives its lease back.
- `hal/sdhci`'s `sdhci_sdio_test` runs the bus over that driver and its register model.
- Mutation specs: `tests/mutations.json`.

## Benchmarks
`sdio_bench`: the bus's own cost, over a controller that answers at once and copies no
data: 56.2 ns for a register read, 71.8 ns for a 1,536-byte frame read by one CMD53. On
the wire they take about 4 us and 123 us at 25 MHz and 4 bits. 2026-12-23, AMD Ryzen 9
5950X (32 hardware threads, not pinned, under WSL2), linux-clang (clang 20, optimized),
under the measurement lock (1-minute load 1.37 to 1.44),
`tools/bench/collect.py --runs 5 --max-load 4 sdio_bench`, fastest median of five.

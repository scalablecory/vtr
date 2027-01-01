# cadence tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec hal/cadence/tests/mutations.json`).

## cadence_test (UART)

`tests/cadence_test.cpp` against a register model: the baud computation against the
TRM's table, init's register sequence, the bounded transmit wait (a FIFO that never
drains), receive, init's FIFO resets (an earlier stage's characters gone; nothing enabled
before the reset ends; a reset that never ends refused after a bound), the receive
interrupt (raised by one character, cleared by `receive`), and, with RTRIG modelled as an
event, a character arriving just after the drain left pending, not stranded.

## cadence_gem_test and cadence_gem_fuzz (GEM)

`tests/cadence_gem_test.cpp` against the register model `vtr/cadence/testing/sim_gem.hpp`:

- init's register programming, the data bus width, a configured MAC, priority queues
  parked (none, one, seven), every init failure with its buffers and mappings given back;
- the packet contract's cases, rings of 2 and 8 wrapped in both directions, the padded
  short frame, a full ring that stops the device and the restart (frames in order), no
  restart while the device holds buffers;
- forged write-backs (zero length, past the buffer, start without end, continuation, end
  without start), a frame over several buffers, a used bit on a descriptor not in flight;
- a full transmit ring, frame size limits, transmit error bits, sends after shutdown, DMA
  refusals for send and receive, a buffer the GEM cannot address, the copy path and a
  lease too small, a second concurrent receive, shutdown with buffers in flight and a
  waiting receive, a transmitter that never stops;
- the interrupt line and `acknowledge`, polled mode, the address filter, `set_link`, the
  PHY drivers on the MDIO port (clause 22 and 45, frames out of range, a port that never
  goes idle), and PHY loopback;
- a frame completed while refill posts (the device run from the DMA domain's `map`: the
  receiver restarted), a lost transmit start written again, also in a program that sleeps
  while the transmitter takes its time to stop (over `exec::event_loop`), a transmit error
  resetting the ring, each cause of one (underrun, retry limit, bus error, refused access)
  waking a program that sleeps with the next frame sent, whether or not the failed one
  came back, a clear-on-write interrupt status, the MDC divider, the transmit interrupts,
  overruns and bus errors counted, a caller's lease with headroom posted from its start,
  MDIO data read only after the frame ends.

`cadence_gem_fuzz` adds concurrent write-backs, lost starts and failing frames, and
checks liveness after its program (two frames taken and one delivered, a frame sent and
completed). Every test checks the model saw no access the hardware refuses, no broken
device rule, and every mapping returned.

## QEMU (platforms/aarch64-kernel)

- `kernel_validate_zcu102_qemu` runs its console on the UART driver, and
  `kernel_uart_input_zcu102_qemu` reads a line typed on the host through the receive
  interrupt (GIC SPI 21, bound with `bind_irq`).
- `kernel_gem_zcu102_qemu` runs the packet contract on QEMU's GEM (PHY loopback, frames by
  interrupt on GIC SPI 57, rings wrapped, and a ring filled until the device stops, then a
  frame received after the restart: with the restart removed, the device keeps its stale
  descriptor and this test fails), and `m1_kernel_zcu102` the M1 web app on it.

## Mutations not in mutations.json

- The earlier `refill` that decided whether the device stopped before posting (also killed
  by `cadence_gem_fuzz_replay`): it is a rewrite of the function, not a local change; the
  restart mutations in `mutations.json` cover the decision it makes.

## Equivalent mutants

- The transmit queue base not rewritten after an error: disabling transmit already
  returns the device's pointer to the base.

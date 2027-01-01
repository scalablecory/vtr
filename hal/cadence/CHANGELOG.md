# Changelog: cadence

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Added: `gem_device::has_room(frames)` (`io::bounded_packet_device`): whether the next sends
  find a place in the ring, asked before a packet is made. It looks at what was sent since.
Usage guide unchanged: the network asks, and a program does not.
- Changed: `gem_device::init` takes the loop's clock, before the config. With it
  `next_deadline()` has the loop look each `tx_look` (250 µs) while frames are queued. A
  start written while the transmitter stopped was lost, and its frame waited until
  something else woke the program. The register model has it as `sim_gem::stop_late`.
- `uart_receiver` (`vtr/cadence/uart_receiver.hpp`): the UART for `serial::port`, which
  gives a program whole lines and sends its texts (decision 0273). `uart::drained()`:
  whether the last character has left the pin.
  Usage guide unchanged: `serial-port`'s guide shows how to send.
- The example for a board sleeps between the controller's interrupts. It gives the
  controller to `exec::on_line` as it is, which calls `acknowledge()`.
- `describe(gem_init_error)`: why the controller does not start, in words for the person who
  runs the program. `gem_config::valid()`: whether the rings and the clock are possible.
- The register model is public, for a program's own tests:
  `vtr/cadence/testing/sim_gem.hpp`.
- A usage guide, [USAGE.md](USAGE.md), with examples that are tested; they replace
  `gem_example` and `uart_example`.
- Fixed: a frame that failed (an underrun, the retry limit, a frame cut by a bus error)
  raised no interrupt, so a program that sleeps left the transmitter stopped until
  something else woke it. `gem_bits::isr_enabled` has the three causes.
- Fixed: a frame that came back with an error bit, as the last one on the ring, left the
  error in the transmit status, and the next good frame was dropped for it.
- Fixed: `gem_device::init` took a bus on which nobody answers (all ones) for a GEM; it is
  `not_gem`.
- Fixed: `uart::init` enabled the port without waiting for its FIFOs' reset to end, as
  Linux's driver does. It waits, at most `uart_max_polls` reads, and returns false when the
  reset does not end.
- `uart` has `room` and `send`, for a writer with a wait of its own.
- `gem.hpp` keeps the declarations and their contracts; the member functions' bodies
  moved, unchanged, into `detail/gem_impl.hpp`, which it includes. No change in
  behaviour or API.
- 13j E8 Packet devices (decision 0096): `gem_device` throws its failures
  (`io::packet_failures`): after `shutdown()` `state_conflict` (`closed`), a refused frame
  `invalid_argument` (was `message_too_long`); a transmitter that does not stop after a
  transmit error fails the device with `io_failure` until the next init (its ring was
  rewritten under it before). `gem_max_frame` is gone: a sent frame fits
  `io::frame_fits`, so an 802.1Q-tagged frame of the MTU (1518 bytes) is sent. The
  register map and bits moved to `gem_regs.hpp` (gem.hpp includes it).
- The GEM's private `detail::dma_wmb`/`dma_rmb`/`dma_mb` moved to `hal/barrier`, the one
  idiom for every ring driver (decision 0095); the receive refill now orders the
  descriptors and buffers read before it (`dma_rmb`). The model checks a `dma_wmb`
  before each transmit start.

## 0.2.0

- GEM review fixes (`plan/reviews/2026-12-12-p13b-gem-phy.md`): the receive restart
  decided after posting, from `RXSTATUS.BNA` (P13BG-1); the transmit start written again
  when lost and the transmit ring reset after an error, with `tx_restarts`, `tx_resets`
  and `tx_dropped` (P13BG-4, 5); a clear-on-write interrupt status written back
  (P13BG-6); outer-shareable barriers on AArch64 (P13BG-7); `gem_config::pclk_hz` and
  `gem_mdc_divider` (P13BG-8); transmit interrupts enabled (P13BG-9). The model gained
  lost starts, failing frames, a clear-on-write status, timed MDIO frames and a device
  step inside `map`; the fuzz target checks liveness.
- The GEM Ethernet MAC (phase 13b, decision 0066): `gem_device<Bus, Dma>`, an
  `io::packet_device` with 64-bit descriptors, checked write-backs, the receive restart
  after a full ring, parked priority queues, `acknowledge()` for its interrupt and
  `set_link()`; `gem_mdio<Bus>`, its MDIO port, for the `phy` library's drivers. Tested
  against a register model of QEMU's GEM and on QEMU xlnx-zcu102; fuzzed
  (`cadence_gem_fuzz`).

## 0.1.0

- 13b review fix: `receive(f)`, the receive interrupt's handler, clears the status before
  draining, so a character arriving after the drain is not stranded (P13B-6).
- First version (phase 13b): the Cadence UART, polled, with the baud search; the
  console of `platforms/aarch64-kernel` on QEMU xlnx-zcu102. The receive interrupt
  (`enable_receive_interrupt`, `ack`, `disable_interrupts`).

# Changelog: lan95xx

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Added: `has_room(frames)` (`io::bounded_packet_device`): whether the next sends find a free
  slot each, asked before a packet is made. A frame of whole USB packets takes two slots, and
  can still be refused.
Usage guide unchanged: the network asks, and a program does not.
- Fixed: a coroutine destroyed while it waited in a `receive()` left the controller with
  the address of freed memory. It panics now, and so does a device destroyed before
  `idle()`.
  Usage guide unchanged: no call of it changes.
- The guide's examples use `raspberry-pi`'s `pi::network_socket` (decision 0246), on the
  simulated Pi and for a real one, and sleep between interrupts. The USB sockets run it.
  The program for a board is on a `pi::computer`, and runs on the simulated Pi.
- The driver compiles for 32-bit targets, which it did not. Nothing else in it changed.
- The model of the chip is public, for a program's own tests:
  `vtr/lan95xx/testing/sim_lan95xx.hpp`.
- A usage guide, [USAGE.md](USAGE.md), with examples that are tested; they replace
  `lan95xx_example`.
- `device::use_address` gives the address for each later `start()`. The USB library's
  supervisor starts the device without one, which failed for good on a Raspberry Pi, whose
  chip has no address of its own, unless an earlier start had been given it and succeeded.
- Fixed: a `run()` begun before the first `start()` returned at once, so nobody followed
  the link. It waits for the start.
- Fixed: before the first `start()` receives and sends failed with `closed`, which ends
  `net::receive_loop` for good. They say `not_connected`, as after a loss, so the loop
  waits for the chip; `closed` is for after `stop()`.
- Fixed: a receive that was canceled, or failed, inside a frame left the rest of it to the
  next receive, which could deliver it as a frame. The rest is dropped.
- With Clang the coroutine frames are far smaller: `start()` 3.8 KB, not 33 KB, and
  `run()` 400 bytes while it waits, not 13.9 KB. A register access takes a frame of its
  own.
- Fixed: a coroutine frame that was refused ended `run()`, after which `detach()` timed out
  for good; it could take the scratch lease along; and a `start()` that it ended could
  leave the device `ready()`. `run()` now goes on, counted in `device_stats::no_memory`.
- `idle()` counts `run()`'s read and register requests too, as `detach()` did, so `start()`
  refuses to run while one is in flight. `ready()` is true once the link has been read.
- Fixed: a send that ended with part of its frame taken left the device inside that frame,
  and the next frames could go out misframed until a restart. The device now stops:
  `gone()` is true, so the supervisor restarts it. New: `device_stats::tx_cut`. Hazards: a
  cut send costs the link; on xHCI a packet whose ACK was lost is not seen.
- Fixed: a whole-packet frame the device refused left its zero-length packet to go out
  alone. It is canceled with its frame.
- `lan95xx.hpp` keeps the declarations and their contracts; the member functions'
  bodies moved, unchanged, into `detail/lan95xx_impl.hpp`, which it includes. No change
  in behaviour or API.
- 13j E8 Packet devices (decision 0096): `device`'s receive and `try_transmit` throw:
  `io_failure` with the code kept (`not_connected` after a loss, sends too, which were
  `closed`; `unsupported` for a second STALL), `state_conflict` (`closed`) after `stop()`,
  `invalid_argument` for a refused frame or lease (was `message_too_long` for a frame).
  A sent frame fits `io::frame_fits`: an 802.1Q-tagged frame of the MTU is sent. The
  packet contract's converted cases run (unplugging the adapter fails the device).
- A deadline on each send, as `cdc::ecm_device`'s: `tx_limit` (default `transmit_limit`,
  2 s) from `try_transmit`, then the transfer is canceled and counted in
  `stats().tx_timeouts`; the slot is freed only at its terminal completion. Each TX slot
  has its own cancel source, which `stop()` cancels. A device that NAKs its bulk OUT for
  good no longer holds the slots forever.
- `registers.hpp` (register map, frame constants, `rx_frame_length`, `full_duplex`) and
  `function.hpp` (IDs, `find_function`, `function_finder`) split from `lan95xx.hpp`,
  which includes both.
- Tests: the recovery case's counters outlived by its receive loop (ASan's
  stack-use-after-scope at teardown) are declared before the fixture.
- Decision 0093 (arming a timer cannot fail): `stats().timer_failures` is removed; the
  reader's and the reset polls' waits are `io::pause_until`, and a reset no longer fails
  `no_buffer_space` for want of a timer.
- Recovery after a USB loss, with `cdc::ecm_device`'s interface: `detach()`, `gone()`,
  `start()` again keeping the address, receives `not_connected` while gone or detached
  (also those the loss canceled), `run()` going on across the loss and its read canceled
  by `stop()`; `function_finder` for `usb::cdc::hub_path`; `detaches` counted. The Pi
  3B's LAN9514 build is now supervised.
- `run()` waits with `io::backoff_until`: a full timer heap no longer makes it read the
  interrupt endpoint back to back (finding P13B-C1).
- Tests: "a failing interrupt endpoint is not a spin" made the endpoint fail
  (`halted_notify` with its clear refused); `stall_everything` alone stalls only control
  requests, so the read stayed pending and the test checked nothing.

## 0.1.0

- First version (phase 13b, decision 0081): the SMSC/Microchip LAN95xx USB Ethernet
  controllers (the Pi 3B's LAN9514) as an `io::packet_device` over any
  `usb::host_controller`: register access by vendor requests, Lite Reset and PHY reset
  with bounded polls, the MAC address given or from the EEPROM, one frame per bulk IN
  transfer, TX command words and a pad byte for whole-packet transfers, the internal
  PHY's link interrupts through the interrupt endpoint; a function model for tests.
- Review 2026-12-12 (P13BS-5, 7, 10, 11, 12, 18): a transfer of whole packets ends with
  a zero-length packet instead of a pad byte (decision 0081 revised; the model now
  refuses bytes past the frame); halted endpoints are cleared; `stop()`, `idle()`,
  `disconnected()` and a restartable `start()`; endpoint sizes checked; the model can
  leave out its RX zero-length packet, and the over-long transfer test checks the discard.

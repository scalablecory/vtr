# lan95xx

Status: experimental (0.1.0). Decision 0081.

Names: target `vtr::lan95xx`, include `<vtr/lan95xx/...>`, namespace `vtr::lan95xx`.

New here? [USAGE.md](USAGE.md) wakes a PC over the network from a Raspberry Pi 3B.

A driver for the SMSC (Microchip) LAN95xx USB 2.0 Ethernet controllers: the LAN9500 and
LAN9500A, and the Ethernet function of the LAN9512/LAN9514 on the Raspberry Pi 1 B+, 2 B
and 3 B. `lan95xx::device<Host, Timers>` is an `io::packet_device` over any
`usb::host_controller` (`libraries/platform/usb`), so the network stack runs over it as
over CDC-ECM. It does not drive the LAN78xx (Pi 3B+) and uses none of the chip's offloads.

- Recognising the function: vendor and product, one interface with bulk IN, bulk OUT
  and interrupt IN.
- Register access by vendor control requests; Lite Reset and PHY reset with bounded
  polls; the MAC address given (`use_address`: the Pi firmware's) or the EEPROM's.
- One frame per bulk IN transfer, delivered in place without its status word and FCS;
  every malformed transfer dropped and counted.
- TX command words in the lease's headroom (or the frame moved up); a transfer of whole
  packets ended with a zero-length packet (USB 2.0 5.8.3), no pad byte (decision 0081's
  revision: the datasheet's text on this could not be read).
- A deadline on each send (`tx_limit`), as `cdc::ecm_device`'s.
- Halted endpoints (bulk IN, bulk OUT, interrupt) cleared with
  CLEAR_FEATURE(ENDPOINT_HALT) and their toggle reset to DATA0.
- `stop()`, a device gone from the bus (`not_connected` from the host: `disconnected()`,
  `gone()`), and `idle()` before a `start()` again.
- Recovery after a USB loss with `cdc::ecm_device`'s interface, so the USB library's
  supervisor (`usb::cdc::supervisor`, `recovery.hpp`) keeps it up behind
  `usb::cdc::hub_path` with `function_finder`: `detach()` (the link down, sends and
  receives `not_connected` until the next start, every transfer canceled and completed,
  bounded by `detach_limit`), `start()` again with the address the device had, and `run()`
  going on across the loss (it reads nothing while the device is down, or not started
  yet). The Pi 3B's LAN9514 build uses it (`examples/web-app/rpi_usb.hpp`). For a program
  on a Pi, `pi::network_socket` (`hal/raspberry-pi`, decision 0246) does the same beside
  keyboards and sticks on one hub.
- The internal PHY: 10/100 auto-negotiation, link interrupts on the interrupt endpoint,
  duplex set from what both ends advertise.

API: `vtr/lan95xx/lan95xx.hpp` (`device`, its `tx_limit`; it includes `function.hpp`
with `is_lan95xx`, `find_function`, `function_finder`, and `registers.hpp`); the
contracts are in their comments.

Examples: the guide's, `lan95xx_first` and `lan95xx_faults` on a simulated Pi with the
model, and `lan95xx_pi`, a board's whole program on a `pi::computer`, there too.

Untrusted input: the bulk IN transfers (RX status words, lengths) and interrupt reports, fuzzed by `lan95xx_rx_fuzz`.
Footprint gate: `lan95xx_footprint`.

## Files

- `include/vtr/lan95xx/lan95xx.hpp`: `device`, `device_stats`, `transmit_limit`; includes
  the two below. A receive cannot be abandoned: cancel it, then await it. The bodies of
  `device`'s member functions are in `include/vtr/lan95xx/detail/lan95xx_impl.hpp`.
- `include/vtr/lan95xx/registers.hpp`: the register requests, registers and bits, PHY
  registers, frame constants, `rx_frame_length`, `full_duplex`.
- `include/vtr/lan95xx/function.hpp`: vendor and product IDs, `function`, `is_lan95xx`,
  `usable`, `find_function`, `function_finder`.
- `include/vtr/lan95xx/testing/sim_lan95xx.hpp`, for this library's tests and a program's
  own (bodies in `include/vtr/lan95xx/testing/detail/sim_lan95xx_impl.hpp`): the function
  model at the USB transfer interface (registers, PHY, framing), with fault switches; it
  records any request the device would refuse.

## Ownership, cancellation, allocation

As CDC-ECM: a receive lease is the bulk IN transfer's until it completes (a dropped
transfer is submitted again with the same lease); a sent lease belongs to its TX slot
until the controller completes it. Each send has a deadline (`tx_limit`, as CDC-ECM's): at
it the slot's own cancel source cancels the transfer, and the slot and its lease come back
only at the transfer's terminal completion. Cancelling a receive cancels its transfer.
Destroying the coroutine that waits for one panics, where `io::packet_device`'s contract
lets it be abandoned: cancel it, then await it. Destroying the device before `idle()`
panics too.
`stop()` (and a disconnect, and `detach()`) refuses new sends and receives (below) and
cancels every transfer of the device's (`run()`'s read and its register requests too);
each completes, and returns its lease, when the host completes it, after which `idle()` is
true and `start()` may run again (it refuses with `invalid_argument` before). `start()`
keeps the scratch lease it is given for the register requests of `run()`. Only coroutine
frames are allocated ("Limits and frames"); the device object holds `Slots` TX transfers,
one halt-clear transfer and a 64-byte interrupt buffer.

### Errors

`device`'s packet operations are converted (decision 0096; `io::packet_device`'s
comment, `vtr/io/packet.hpp`), as `cdc::ecm_device`'s are; `start()`, `detach()` and the
register requests keep their `io::result` codes. A receive throws from its awaiter's
`await_resume` (the completion callbacks stay `noexcept`), with the caller's lease back
in its pool first; `try_transmit` throws before taking the frame, which goes back to its
pool during unwinding.

- `io_failure` (`not_connected`): every receive and send before the first `start()`
  (unless `stop()` was called), and after a disconnect, a cut send
  (`gone()`) or `detach()`, a receive the loss canceled included, until the next
  `start()`. The code is kept, so `net::receive_loop` backs off and retries rather than
  ending.
- `io_failure` (`unsupported`): a receive whose bulk IN stalled again after its halt was
  cleared, or whose clear stalled; `io_failure` with the controller's code for a receive
  whose transfer failed otherwise.
- `state_conflict` (`closed`): after `stop()`.
- `invalid_argument` (`invalid_argument`): a frame that is empty or longer than the MTU
  and header, 4 bytes more with a VLAN tag (`io::frame_fits`); a frame whose lease has
  no room for the TX command words; a receive lease short of `receive_room()`.

Values: a received frame's size; `canceled`; `no_buffer_space` from `try_transmit` when
the slots it needs are taken. A malformed bulk IN transfer is dropped and counted, never
reported (line-rate input). A send that fails or times out after `try_transmit` returned
is counted, not reported to the sender. The callers' conversion boundary is netstack's
`attach_device` and receive loops (`libraries/net/netstack`, README, Errors).

A coroutine frame that is refused throws `out_of_space`. Out of `start()`: the device is
not `ready()`, and `start()` may run again. `run()` is the conversion boundary for its own
requests: it counts the frame (`no_memory`) and makes them again after `notify_period`.

## Limits and frames

- Frames received of 14 to 1514 bytes (a VLAN-tagged one longer than that is dropped);
  frames sent of 1 to 1514 bytes, 1518 with an 802.1Q tag the stack wrote; a receive
  lease needs `receive_room()` (1600 bytes at full speed, 2048 at high speed).
- Destroying a coroutine that waits for a receive panics. Other packet devices let the
  receive go, as `io::packet_device` asks; here cancel it and await its end first.
- `Slots` transfers in flight (default 16), else `no_buffer_space`; a frame whose
  transfer is whole packets takes two (its zero-length packet).
- A send waits at most `tx_limit` (`transmit_limit`, 2 s) from `try_transmit` for the
  device to take it, then is canceled (`tx_timeouts`); a device that NAKs its bulk OUT
  for good holds no slot past it.
- A send that ended, for whatever reason, with part of its frame taken, or with the frame
  taken and its zero-length packet not, stops the device: `gone()` is true, `tx_cut`
  counts it, and `detach()` and `start()` (its Lite Reset) bring it back. The USB
  library's supervisor does that. A send the device took nothing of
  (`usb::transfer::untouched`) only frees its slot.
- Endpoints: bulk IN and OUT of at least 8 bytes, an interrupt endpoint of 4 to 64
  bytes; other functions are not taken.
- Resets: at most `reset_polls` (100) reads 10 ms apart; MII accesses: at most
  `mii_polls` (100) reads of MII_ADDR; every control request under the USB core's
  `request_limit` (5 s).
- Coroutine frames: `start()`, `run()` and `detach()` are tasks; a register access is one
  more under them and `usb::control`'s, a PHY access several. A send, a receive and
  `run()`'s read take none. Clang puts an awaited frame in its caller's, but not a
  register access's, nor those of a PHY interrupt or a halt, which would be held for as
  long as `run()` waits. Bytes, linux-clang and linux-gcc: `start()` 3,808 and 1,248,
  `run()` 400 and 632, a register access 536 and 872. A `start()` over the model takes 75
  and 184.
- `run()` reads every `notify_period` (100 ms); after a failed read it waits out the
  period (`io::pause_until`, which always waits: decision 0093), never a spin (P13B-C1).

## Known hazards

- The model and the driver come from the same reading of the datasheets, and QEMU has no
  LAN95xx: nothing independent has run the driver. A board (phase 15) is the check.
- `run()` acts on PHY interrupts only; other INT_STS events (RX FIFO overflow, TX stop)
  are not read or counted.
- RX assumes the device ends a transfer of whole packets with a zero-length packet
  (review P13BS-7, unverified). If it does not, the next frame joins that transfer: the
  first is still delivered and the one that joined it is dropped as trailing bytes, a
  frame lost, never one misframed (`without the device's zero-length packet`).
- TX framing (ZLP, no pad byte) follows the USB rule, not the chip's documentation,
  which could not be read for the revision; a board (phase 15) confirms it.
- A send that ends inside its frame costs the link: the driver takes the device to be
  misframed and stops it ("Limits and frames"). Without a supervisor it stays down until
  the composition runs `detach()` and `start()`.
- On xHCI, a packet the device took whose ACK was lost just before the stop looks like
  one it never took. The driver then goes on, with the device inside that frame.

To verify on hardware: whether the device drops a cut frame at the next short packet. The
documentation does not say; if it does, the stop is not needed. Also MAC_CR.RCVOWN in half
duplex, the lamps of the socket (LED_GPIO_CFG is never written), and that HW_CFG.RXDOFF is
0 after a reset, which the driver relies on.

## Not supported

Multiple frames per transfer (MEF) and burst cap, checksum offload, VLAN tags and
filtering, the multicast hash filter (all multicast is passed), promiscuous mode, flow
control (pause frames), EEPROM programming, Wake-on-LAN and USB suspend, the LAN78xx.

## Verification

- `lan95xx_test` (linux-gcc, linux-clang, linux-asan) over the simulated host and the
  function model: finding the function, bring-up and its failures (resets and MII accesses
  that never finish, short and stalled register requests), the packet contract at 64- and
  512-byte packets, RX and TX framing (the zero-length packet included), the transmit
  deadline, sends cut inside their frame, link changes through PHY interrupts, halted
  endpoints, `stop()` and a second `start()`, a device gone from the bus, detach and
  recovery, receives cut inside a frame, and `use_address`, `run()`, `stop()`, sends and
  receives before the first start.
- `lan95xx_refused_test`: `start()` and `run()` with coroutine frames refused;
  `lan95xx_frames`: the frames' sizes.
- `lan95xx_rx_fuzz`: hostile bulk IN transfers.
- The supervisor over this device: the Pi 3B's LAN9514 twin
  (`m1_sim_rpi_3b_lan_usb_loss`).

Per-test evidence is in `tests/README.md`; the mutation specs are in
`tests/mutations.json`, each killed but one equivalent mutant (`tests/README.md` says
why).

## Benchmarks

`lan95xx_bench`: a 1514-byte frame out and one in over the simulated host and model at
512-byte packets (driver plus model, a ceiling): 1,262 ns for the pair. 2026-12-16, Intel
Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), linux-clang (clang 20,
optimized), under the measurement lock on a quiet machine (1-minute load 0.99 to 1.14, no
other work), `tools/bench/collect.py --runs 5 lan95xx_bench`, fastest median of five.

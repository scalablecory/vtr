# cadence

Status: experimental (0.2.0). Decisions 0025, 0050, 0066.

Names: target `vtr::cadence`, include `<vtr/cadence/...>`, namespace `vtr::cadence`.

New here? [USAGE.md](USAGE.md) lists the machines on a network, and talks over a serial port.

Drivers for Cadence IP blocks found on Xilinx Zynq UltraScale+ (QEMU `xlnx-zcu102`) and
the Raspberry Pi 5's RP1: the UART and the GEM Ethernet MAC with its MDIO port.
Header-only templates over a `regs::block` bus (and, for the GEM, a DMA domain).

- The Cadence UART (`cdns,uart-r1p12`): 8N1, transmit polled, receive polled or by its
  interrupt (a character arriving after the drain is never stranded), a baud setting
  within 3% of the rate asked for or refused.
- The GEM (`cdns,gem`) as an `io::packet_device` and `io::event_source`: one receive and
  one transmit queue of 64-bit descriptors, its interrupt, the transmitter started again
  after a lost start and its ring reset after an error, the receiver restarted when it
  stopped at a full ring, all multicast through the hash filter, the MDC divider from the
  pclk, the mode the PHY negotiated, priority queues parked.
- The GEM's MDIO port (clause 22 and 45 frames), the bus the `phy` library's drivers take.

API: `vtr/cadence/uart.hpp` (`uart`, `uart_baud`) and `vtr/cadence/gem.hpp`
(`gem_device`, `gem_mdio`, `gem_config`, `gem_mdc_divider`); the contracts are in the
headers' comments. A start that the transmitter lost interrupts nobody, so the GEM's
`next_deadline()` has `exec::event_loop`, `exec::run` and `exec::on_line` look each
`tx_look` (250 µs) while frames are queued; a loop of your own must do the same.

Examples: the guide's, `cadence_first`, `cadence_faults` and `cadence_serial` on the register
models, and `cadence_board`, booted on QEMU's ZCU102.

Untrusted input: the GEM's descriptor write-backs (lengths, start and end of frame, used
bits anywhere), fuzzed by `cadence_gem_fuzz`; the UART's receive register is a byte (no
parser).
Footprint gate: `cadence_footprint`; the composition's `m1_footprint_kernel`.

## Files
- `include/vtr/cadence/uart.hpp`: the UART and the baud search.
- `include/vtr/cadence/uart_receiver.hpp`: `uart_receiver`, the UART for `serial::port`,
  which gives a program whole lines.
- `include/vtr/cadence/gem.hpp`: `gem_mdio`, `gem_device`, declared with their contracts,
  and `gem_init_error` with its words (`describe`).
- `include/vtr/cadence/detail/gem_impl.hpp`: the bodies of `gem_mdio`'s and
  `gem_device`'s member functions.
- `include/vtr/cadence/gem_regs.hpp`: the GEM's registers and bits (`gem_reg`,
  `gem_bits`).
- `include/vtr/cadence/testing/sim_gem.hpp`, for this library's tests and a program's own
  (bodies in `include/vtr/cadence/testing/detail/sim_gem_impl.hpp`): a register model of
  the GEM as QEMU 11.1.4 behaves (the cached receive descriptor and its stop, the address
  filter, priority queues that must be parked, MDIO to the `phy` library's PHY model, PHY
  loopback) and as silicon may (lost transmit starts, a frame that fails with the queue
  pointer reset, a clear-on-write interrupt status, MDIO frames that take time), with a
  checking DMA domain whose `on_map` hook lets the device run in the middle of the
  driver's work.

## Ownership, cancellation, allocation
The UART owns no memory: one bus pointer and a dropped-byte counter. The GEM owns every
lease posted to its receive ring and every frame in flight on its transmit ring until the
device is done with it (its used bit set) or `shutdown()`, which stops the receiver and
transmitter first (waiting, bounded, for a frame being sent), then releases every lease
and unmaps every mapping. Its rings live in caller memory (`memory_needed(rx, tx)` bytes,
64-byte aligned, below a 4 GiB boundary as the device sees it, mapped once). One receive
at a time: a second concurrent `receive` completes at once with `no_buffer_space` and its
lease. A canceled receive completes with `canceled` and its lease.

### Errors

`gem_device` is converted (decision 0096; `io::packet_device`'s comment,
`vtr/io/packet.hpp`). A receive throws from its awaiter's `await_resume`, never from
`poll()`, `acknowledge()`, `set_link()` or `shutdown()` (all `noexcept`), with the
caller's lease back in its pool first; `try_transmit` throws before taking the frame,
which goes back to its pool during unwinding.

- `io_failure` (`io_failure`): every receive and send once the device failed: after a
  transmit error, the transmitter did not stop within `gem_tx_stop_polls` reads, so its
  ring cannot be reset under it. The frames on that ring stay the device's until
  `shutdown()`; the failure holds until the next `init()`.
- `state_conflict` (`closed`): after `shutdown()`, or before `init()`.
- `invalid_argument` (`invalid_argument`): a frame that is empty or longer than the MTU
  and header, 4 bytes more with a VLAN tag (`io::frame_fits`).

Values: a received frame's size; `canceled`; `message_too_long` for a frame longer than
a caller's lease too small to post (dropped, counted in `rx_too_long`: the peer chose its
length); `no_buffer_space` from a second receive while one waits, and from `try_transmit`
for a full ring or a lease the DMA domain cannot map. A transmit error the transmitter
stops for is not a failure: the queued frames are dropped and counted (`tx_dropped`), as
a link drops frames. `init()` is not converted: it returns
`std::expected<void, gem_init_error>`. The callers' conversion boundary is netstack's
`attach_device` and receive loops (`libraries/net/netstack`, README, Errors).

## Limits and frames
- Rings of 2 to 256 descriptors; at most n - 1 frames in flight on a transmit ring of n.
- Frames of 1 to 1514 bytes sent, 1518 with an 802.1Q tag the stack wrote (no FCS, no
  jumbo frames, no VLAN tag insertion); received
  frames up to the 2048-byte buffer, a frame over several buffers dropped.
- `receive` is an awaiter, not a coroutine: no frame.

### Bounded waits

`uart::init` waits at most `uart_max_polls` reads for the FIFOs' reset to end, then returns
false and leaves the port off (another `init` starts over).
`put` waits for room in the transmit FIFO at most `uart_max_polls` reads, then drops the
byte and counts it (`dropped()`); `receive` reads at most `uart_max_polls` characters.
An MDIO frame waits at most `gem_mdio_polls` reads for the port to go idle (then
`mdio_error::timeout`); stopping the transmitter waits at most `gem_tx_stop_polls` reads
(then `tx_stop_timeouts` counts it).

## Known hazards
- RTRIG's behaviour on the silicon (an event, as UG1085 words it, or a level) is not
  settled here: QEMU recomputes it from the level. `receive` is correct under both (the
  model's `event` mode shows the event case); phase 15 checks it on a ZynqMP board.
- The GEM needs a coherent DMA domain (`static_assert`): QEMU is; on the ZynqMP the GEM is
  coherent only through the CCI with its AXI cache attributes set, which phase 15 checks
  (or adds cache maintenance).
- Ordering: descriptor words and doorbells are ordered with outer-shareable barriers on
  AArch64 (`dmb oshst` before handing a descriptor over and before a doorbell, `dmb
  oshld` after a used bit, `dmb osh` between posting receive buffers and reading the
  receive status), as the device is not in the CPUs' inner-shareable domain; x86-64
  needs a compiler barrier, and `mfence` for the store-then-load case. They are
  `hal/barrier`'s, every ring driver's idiom (decision 0095); the receive refill also
  orders what was read before it (`dma_rmb`). TCG does not reorder, so only silicon
  (phase 15) shows whether they are enough.
- The GEM's transmit clock must follow the link speed on silicon (the ZynqMP's
  `GEMx_REF_CTRL` in CRL_APB, which QEMU does not model): `set_link` sets only the MAC.
- The MDC divider is set only when the composition gives the pclk (the tree's `pclk`
  clock); without it the divider is kept as found, which on silicon may run MDC over
  2.5 MHz (QEMU does not model MDC).
- The receive restart (rewriting `NWCTRL` when `RXSTATUS.BNA` says the device stopped)
  follows QEMU's caching; the TRM has the device re-read on the next frame on its own, in
  which case the rewrite is harmless. Not yet seen on silicon.
- The transmit restart and error reset follow UG1085 (a start written while transmitting
  is ignored; an error returns the queue pointer to the base); QEMU has neither (its
  transmit runs inside the start write), so only the register model shows them.
- A transmit error drops every frame queued at the time (counted in `tx_dropped`), except
  one that came back with an error bit (`tx_errors`);
  an AXI response error on the receive side is only counted (`bus_errors`).
- Transmit errors: an underrun, the retry limit, a frame cut by a bus error and a refused
  bus access each raise the interrupt, as only `poll()` starts the transmitter again. The
  register model raises all four. QEMU's GEM has one path, the bus error's cause, for a
  descriptor longer than its buffer, which this driver never writes: so no QEMU test shows
  a transmit error.
- A link change raises no interrupt (QEMU's PHY has none; a board's is on a GPIO): the
  composition polls the PHY.

## Not supported
- Checksum and segmentation offload, jumbo frames, VLAN, PTP
  timestamps, priority queues for traffic (they are parked), the specific-address and
  hash filters beyond "all multicast", pause frame generation, the 32-bit descriptor
  form, non-coherent DMA.
- For the UART: the transmit interrupts, the receive timeout (not needed with a watermark
  of one), a byte stream over the UART, flow control, other frame formats.

## Verification
- `cadence_test`: the UART against a register model: the baud table, init and its FIFO
  resets (also one that never ends), the bounded transmit wait, receive and its interrupt,
  and the contracts of `serial-port`'s receivers and senders.
- `cadence_gem_test` against the register model: init and its every failure, the packet
  contract, the rings, forged write-backs, each transmit error (the program woken, the
  next frame sent), a lost start that nothing tells of, DMA refusals, shutdown, the
  interrupt, `set_link`, the MDIO port and the PHY drivers; every test checks that the
  model saw no refused access and every mapping returned.
- `cadence_gem_fuzz`: concurrent write-backs, lost starts and failing frames, with a
  liveness check after each program.
- QEMU: `kernel_validate_zcu102_qemu`, `kernel_uart_input_zcu102_qemu` (the UART),
  `kernel_gem_zcu102_qemu` (the packet contract), `m1_kernel_zcu102` (the web app) and
  `kernel_guides_cadence_qemu` (the guide's board code). No real board yet.

Per-test evidence is in `tests/README.md`; the mutation specs, each killed, are in
`tests/mutations.json`.

## Benchmarks
`benchmarks/cadence_bench.cpp` (the baud search and a transmit over the model) and
`benchmarks/gem_bench.cpp` (a frame received and transmitted through the driver and its
model). Not yet measured: the machine was shared while these landed (load average 30 to
87).

# cadence

Status: experimental (0.2.0). Decisions 0025, 0050, 0066.

Drivers for Cadence IP blocks found on Xilinx Zynq UltraScale+ (QEMU `xlnx-zcu102`) and
the Raspberry Pi 5's RP1: the UART and the GEM Ethernet MAC with its MDIO port.
Header-only templates over a `regs::block` bus (and, for the GEM, a DMA domain).

- `vtr/cadence/uart.hpp`: the Cadence UART (`cdns,uart-r1p12`), 8N1, transmit polled,
  receive polled or by its interrupt (`enable_receive_interrupt`: the watermark at one
  character, so a lone byte raises it; the handler is `receive(f)`, which clears the
  status first and then drains, so a character arriving after the drain raises RTRIG
  again whether RTRIG is an event, as UG1085 describes it, or follows the level, as
  QEMU models it; `disable_interrupts`); `init` resets both FIFOs; `uart_baud(clock,
  baud)` picks the baud generator and divider within 3% of the rate asked for (refused
  otherwise).
- `vtr/cadence/gem.hpp`: the GEM (`cdns,gem`), `gem_device<Bus, Dma>`, an
  `io::packet_device` and `io::event_source`: one receive and one transmit queue with
  64-bit descriptors, 2048-byte receive buffers posted one per descriptor, the receive
  and transmit interrupts (`acknowledge()` reads and clears the causes: by the read, or
  by writing them back on a GEM built clear-on-write), transmit completions reclaimed by
  `poll()` (woken by the transmit-complete interrupt), the transmitter started again
  when a start was lost and its ring reset after a transmit error, the receiver
  restarted when it stopped at a full ring (decided after posting, from `RXSTATUS.BNA`),
  broadcast and all multicast received (the hash filter all ones), the MAC from specific
  address 1 or the configuration, the MDC divider from the pclk (`gem_config::pclk_hz`,
  `gem_mdc_divider`), `set_link()` with the mode the PHY negotiated, and priority queues
  parked. `gem_mdio<Bus>` is its MDIO port (clause 22 and 45 frames), the bus the `phy`
  library's drivers take.

Examples: `examples/uart_example.cpp` (the UART over a register model),
`examples/gem_example.cpp` (the GEM over its register model: the PHY found and
negotiated, a frame received and echoed).

Untrusted input: the GEM's descriptor write-backs (lengths, start and end of frame, used
bits anywhere), fuzzed by `cadence_gem_fuzz`; the UART's receive register is a byte (no
parser).
Footprint gate: `cadence_footprint`; the composition's `m1_footprint_kernel`.

## Files
- `include/vtr/cadence/uart.hpp`: the UART and the baud search.
- `include/vtr/cadence/gem.hpp`: the GEM's registers and bits, `gem_mdio`, `gem_device`.
- `tests/sim_gem.hpp`: a register model of the GEM as QEMU 11.1.4 behaves (the cached
  receive descriptor and its stop, the address filter, priority queues that must be
  parked, MDIO to the `phy` library's PHY model, PHY loopback) and as silicon may (lost
  transmit starts, a frame that fails with the queue pointer reset, a clear-on-write
  interrupt status, MDIO frames that take time), with a checking DMA domain whose
  `on_map` hook lets the device run in the middle of the driver's work.

## Ownership and lifetime
The UART owns no memory: one bus pointer and a dropped-byte counter. The GEM owns every
lease posted to its receive ring and every frame in flight on its transmit ring until the
device is done with it (its used bit set) or `shutdown()`, which stops the receiver and
transmitter first (waiting, bounded, for a frame being sent), then releases every lease
and unmaps every mapping. Its rings live in caller memory (`memory_needed(rx, tx)` bytes,
64-byte aligned, below a 4 GiB boundary as the device sees it, mapped once). One receive
at a time: a second concurrent `receive` completes at once with `no_buffer_space` and its
lease. A canceled receive completes with `canceled` and its lease.

## Bounded waits
`put` waits for room in the transmit FIFO at most `uart_max_polls` reads, then drops the
byte and counts it (`dropped()`); `receive` reads at most `uart_max_polls` characters.
An MDIO frame waits at most `gem_mdio_polls` reads for the port to go idle (then
`mdio_error::timeout`); stopping the transmitter waits at most `gem_tx_stop_polls` reads
(then `tx_stop_timeouts` counts it).

## Limits and frames
- Rings of 2 to 256 descriptors; at most n - 1 frames in flight on a transmit ring of n.
- Frames of 1 to 1514 bytes sent (no FCS, no jumbo frames, no VLAN tag room); received
  frames up to the 2048-byte buffer, a frame over several buffers dropped.
- `receive` is an awaiter, not a coroutine: no frame.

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
- A transmit error drops every frame queued at the time (counted in `tx_dropped`);
  an AXI response error on the receive side is only counted (`bus_errors`).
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
Mutation specs: `tests/mutations.json` (`tools/mutate.py --spec`; GEM's DMA barriers).
UART: `tests/cadence_test.cpp` against a register model: the baud computation against
the TRM's table, init's register sequence, the bounded transmit wait (a FIFO that never
drains), receive, init's FIFO resets (an earlier stage's characters gone), the receive
interrupt (raised by one character, cleared by `receive`), and with RTRIG modelled as
an event, a character arriving just after the drain left pending, not stranded. On
QEMU: `kernel_validate_zcu102_qemu` (`platforms/aarch64-kernel`) runs its console on
this driver, and `kernel_uart_input_zcu102_qemu` reads a line typed on the host through
the receive interrupt (GIC SPI 21, bound with `bind_irq`). Mutations killed: the
watermark left at its reset value of 32, the status never cleared, the FIFO resets
dropped from `init`, the status cleared after the drain instead of before.

GEM: `tests/gem_test.cpp` against `tests/sim_gem.hpp`: init's register programming, the
data bus width, a configured MAC, priority queues parked (none, one, seven), every init
failure with its buffers and mappings given back, the four packet contract cases, rings
of 2 and 8 wrapped in both directions, the padded short frame, a full ring that stops the
device and the restart (frames in order), no restart while the device holds buffers,
forged write-backs (zero length, past the buffer, start without end, continuation, end
without start), a frame over several buffers, a used bit on a descriptor not in flight,
a full transmit ring, frame size limits, transmit error bits, sends after shutdown, DMA
refusals for send and receive, a buffer the GEM cannot address, the copy path and a lease
too small, a second concurrent receive, shutdown with buffers in flight and a waiting
receive, a transmitter that never stops, the interrupt line and `acknowledge`, polled
mode, the address filter, `set_link`, the PHY drivers on the MDIO port (clause 22 and
45, frames out of range, a port that never goes idle), and PHY loopback; after the
review of 2026-12-12 (`plan/reviews/2026-12-12-p13b-gem-phy.md`): a frame completed while
refill posts (the device run from the DMA domain's `map`: the receiver restarted, P13BG-1),
a lost transmit start written again (P13BG-4), a transmit error resetting the ring
(P13BG-5), a clear-on-write interrupt status (P13BG-6), the MDC divider (P13BG-8), the
transmit interrupts (P13BG-9), overruns and bus errors counted (P13BG-16), a caller's
lease with headroom posted from its start (P13BG-17), MDIO data read only after the
frame ends (P13BG-18). `cadence_gem_fuzz` adds concurrent write-backs, lost starts and
failing frames, and checks liveness after its program (two frames taken and one
delivered, a frame sent and completed). Every test
checks the model saw no access the hardware refuses, no broken device rule, and every
mapping returned. On QEMU: `kernel_gem_zcu102_qemu` runs the packet contract on QEMU's
GEM (PHY loopback, frames by interrupt on GIC SPI 57, rings wrapped, and a ring filled
until the device stops, then a frame received after the restart: with the restart
removed, the device keeps its stale descriptor and this test fails), and
`m1_kernel_zcu102` the M1 web app on it. Mutations killed (`tools/mutate.py`, test
`cadence_gem_test` unless named): the receive restart dropped, a restart on every post,
start of frame not required, continuations not dropped, the length not bounded by the
buffer, unposted descriptors read (`cadence_gem_fuzz_replay`), transmit reclaimed
without its used bit, n frames in flight instead of n - 1, transmit errors not counted,
misaligned buffers posted, priority queue 1 not parked, the MAC's high word not written,
the hash filter left empty, 100 Mb/s not set, interrupts not counted, the transmitter
stop timeout not counted, the copy path skipped, the ring not filled at init; after the
review of 2026-12-12: the pre-fix `refill` (stop decided before posting; also by
`cadence_gem_fuzz_replay`), no receive restart, BNA not cleared, a lost start not
written again, a start written while busy, no ring reset after an error, a clear-on-write
status not written back (in `acknowledge` and in `quiesce`), written back on a
read-clear GEM, the MDC divider kept, a divider table row off, a pclk past the table
accepted, either transmit interrupt not enabled, overruns or bus errors not counted, a
spare posted without `clear()`, no MDIO wait after the frame. Equivalent: the transmit
queue base not rewritten after an error (disabling transmit already returns the pointer
to the base).

## Benchmarks
`benchmarks/cadence_bench.cpp` (the baud search and a transmit over the model) and
`benchmarks/gem_bench.cpp` (a frame received and transmitted through the driver and its
model). Not yet measured: the machine was shared while these landed (load average 30 to
87).

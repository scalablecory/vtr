# e1000

Status: experimental (0.1.0). Decisions 0025, 0039, 0060, 0246.

Names: target `vtr::e1000`, include `<vtr/e1000/...>`, namespace `vtr::e1000`.

Drivers for two Intel gigabit Ethernet controllers, independent of any platform: the
82574L (QEMU `e1000e`) and the 82576 (QEMU `igb`). One driver, `nic_device<Bus, Dma,
Chip>`, holds the rings, buffer ownership, the receive awaiter and the statistics; a chip
type holds what differs: the queue registers, the descriptor formats (legacy on the
82574L, advanced on the 82576) and the MSI-X wiring. The driver reaches the registers
through a `regs::bus` (BAR0 mapped, or a register model) and maps buffers through the
device's `machine::dma_domain` (decision 0039). [USAGE.md](USAGE.md) shows it in use.

- The 82574L (PCI device 0x10d3) and the 82576 (0x10c9), one receive and one transmit
  ring each, receive and link changes on MSI-X vectors or polled.
- The PCI function: BAR0 mapped, memory decoding and bus mastering on, the MSI-X table
  mapped and enabled.
- `card`: all of it as one object that starts in one call, over a `pci::host` (decision
  0246). It takes its rings from the page heap, ends its DMA before it gives them back,
  and notices within a second that the card is gone or was reset.

API: `vtr/e1000/card.hpp` (`card`, `e1000e_card`, `igb_card`); below it
`vtr/e1000/nic.hpp` (`nic_device`, `nic_config`, `nic_stats`, `init_error`),
`vtr/e1000/e1000e.hpp` (`e1000e_device`), `vtr/e1000/igb.hpp` (`igb_device`) and
`vtr/e1000/pci.hpp` (`pci_function`); the contracts are in the headers' comments.

Each device is an `io::packet_device` and an `io::event_source`. Why one component with a
chip type rather than two drivers (decision 0060): the two controllers share the register
model of the e1000 family (CTRL, STATUS, MDIC, ICR/IMS, RCTL/TCTL, receive address 0) and
the whole ring discipline; what differs is a page of register offsets, two descriptor
layouts and the interrupt routing. An image names one chip, and the other's code is not
instantiated: `m1_footprint_uefi_e1000e` and `m1_footprint_uefi_igb` check that each web
application image holds its own chip alone and no virtio-net.

Untrusted input: what the device writes back (receive descriptors' status, errors and length; transmit descriptors' done bit), fuzzed by `e1000_writeback_fuzz`
Footprint gate: `e1000_footprint`, `m1_footprint_uefi_e1000e`, `m1_footprint_uefi_igb`

## Files

Header-only.

- `include/vtr/e1000/card.hpp`: `card`, `card_options`, `card_error` and `is_card`;
  `include/vtr/e1000/detail/card_impl.hpp` has its bodies.
- `include/vtr/e1000/nic.hpp`: `nic_device`, the common driver (one receive and one
  transmit ring) over a register bus, a DMA domain and a `chip`; `nic_config`,
  `nic_stats`, and `init_error` with its words, `describe`.
- `include/vtr/e1000/e1000e.hpp`: `e1000e_chip` and `e1000e_device`, the 82574L's
  register layout, legacy descriptors and MSI-X wiring.
- `include/vtr/e1000/igb.hpp`: `igb_chip` and `igb_device`, the 82576's advanced
  descriptors, queue enables and MSI-X wiring.
- `include/vtr/e1000/testing/sim_nic.hpp`: the register models of both chips, for this
  library's tests and a program's own (bodies in
  `include/vtr/e1000/testing/detail/sim_nic_impl.hpp`).
- `include/vtr/e1000/testing/sim_pc.hpp`: `sim_pc`, a PC with such cards in its slots, for
  a program over `card`: frames, the cable, a card pulled out, a line that never fires.
- `include/vtr/e1000/pci.hpp`: `pci_function`: BAR0 and the MSI-X table mapped, memory
  decoding and bus mastering enabled.

## Ownership, cancellation, allocation

Every lease posted to the device stays the driver's until the device completes it (DD
written back) or until `shutdown()` (also the destructor) resets the device and then
releases it. Receive swaps the caller's empty lease into the ring for the filled one,
whose active region is the frame; a caller lease below `rx_buffer_bytes` (2048) gets a
copy, and a frame that does not fit it completes with `message_too_long` (counted in
`rx_too_long`), never cut short. Transmit takes ownership; a full ring fails with
`no_buffer_space`. A DMA mapping the domain refuses is a counted resource failure
(`dma_map_failures`): a send fails with `no_buffer_space`, a receive buffer waits as a
spare until a later `poll()` maps it, and init fails with `no_memory` if the rings cannot
be mapped. The reset waits are bounded: a device whose CTRL.RST never clears fails `init`
with `reset_timeout`, and at shutdown it is fatal (a panic), since its buffers may still
be written. One that left the bus (STATUS all ones) does no DMA, and is no panic. Both
chips refuse a frame shorter than 17 bytes: the driver fills it with zeros up to there,
and the chip up to the 60 bytes of Ethernet.

A `pci_function` may probe function after function. Each probe forgets the last one, and a
refused one leaves no function. A driver holds its own copy of the bus it was given at
`init`, so a probe does not disturb one that runs.

### Errors

`nic_device` is converted (decision 0096; `io::packet_device`'s comment,
`vtr/io/packet.hpp`). A receive throws from its awaiter's `await_resume`, never from
`poll()`, `link_changed()` or `shutdown()` (all `noexcept`), with the caller's lease back
in its pool first; `try_transmit` throws before taking the frame, which goes back to its
pool during unwinding.

- `io_failure` (`io_failure`): every receive and send once the device was removed. A
  surprise-removed PCIe function answers every read with all ones; `link_changed()` sees
  STATUS read so (`removals`), stops the driver and reports the link down. `shutdown()`
  then releases the buffers without resetting the device (it is gone from the bus, so its
  DMA is too), and the failure holds until the next `init()`. A removal that `shutdown()`
  is the first to see, before or after its reset, ends the same way. The composition calls
  `link_changed()` on the link interrupt, which a removed device does not raise: a
  composition that must notice removal calls it periodically too.
- `state_conflict` (`closed`): after `shutdown()`, or before `init()`.
- `invalid_argument` (`invalid_argument`): a frame that is empty or longer than the MTU
  and header, 4 bytes more with a VLAN tag (`io::frame_fits`), or one shorter than 17
  bytes whose lease has no room to fill it.

Values: a received frame's size; `canceled`; `message_too_long` for a frame longer than a
caller's lease too small to post (dropped, counted in `rx_too_long`: the peer chose its
length); `no_buffer_space` from a second receive while one waits, and from `try_transmit`
for a full ring or a lease the DMA domain cannot map. `init()` is not converted: it
returns `std::expected<void, init_error>`. `card::start()` throws, and holds nothing then:
`io_failure` with `not_connected` (nobody there), `timed_out` or `io_failure`;
`invalid_argument` (`unsupported`); `out_of_space` (`no_space`). The callers' conversion
boundary is netstack's `attach_device` and receive loops (`libraries/net/netstack`,
README, Errors).

### Cancellation

A canceled receive completes with `error::canceled` at the next `poll()`; its lease is
returned to the caller. One receive waits at a time: a second while one waits completes
at once with `error::no_buffer_space` and its lease, the first staying the waiter.

### The rings

The receive ring of n descriptors holds n - 1 buffers: the descriptor at RDT is always
unposted (RDT equal to RDH reads as an empty ring). The driver consumes completed
descriptors in order from its own index, behind the device's head, and posts spares at
RDT, writing RDT once per batch; it never reads RDH. A write-back is read only where a
buffer is posted. What it says is the device's word and is checked:
- length 0, or past the buffer (`rx_buffer_bytes`): dropped, `rx_bad_length`;
- no EOP (a frame spread over descriptors, which no frame of at most 1522 bytes needs with
  2048-byte buffers): dropped with every continuation through the one with EOP,
  `rx_fragmented`;
- a receive error (CE, SE, SEQ, CXE, RXE): dropped, `rx_errors`. The checksum error bits
  (TCPE, IPE) are not acted on: the stack checks every checksum itself.
Each dropped buffer goes back to the ring. The transmit ring of n descriptors holds n - 1
frames, one descriptor each with RS; completed descriptors are reclaimed in order from
the driver's index while their DD is set, and only those in flight are read.

### Interrupts

`nic_config::rx_vector` and `link_vector` are MSI-X entries (`no_vector`: none, the
composition polls); the composition programs the table (`pci_function::set_msix`).
Interrupts only wake the core: the run loop polls the driver. Transmit completions raise
nothing (reclaimed by polling, as in virtio).
- 82574L: IVAR routes RxQ0 and Other; EIAC clears those causes when the message is sent,
  which also clears their IMS bits (without CTRL_EXT.IAME), so the driver sets IMS.RXQ0
  again after it takes completed descriptors (`interrupt_rearms`), and `link_changed()`
  clears ICR.LSC and Other and sets their mask again. A cause pending when it is unmasked
  interrupts then, so no frame is left without a wakeup.
- 82576: GPIE MSI-X mode, IVAR0 for receive queue 0 and IVAR_MISC for the other causes,
  EIAC clears EICR as the message is sent; EIMS stays set (GPIE.EIAME clear), so nothing is
  re-armed. `link_changed()` clears ICR.LSC, so the next change raises the other cause
  again.

### Link

`link_up()` is STATUS.LU as of init or the last `link_changed()`, which the composition
calls on the link interrupt; the UEFI web application forwards it to DHCP and mDNS as it
does for virtio-net. Init sets CTRL.SLU, clears forced speed and duplex, and on the 82576,
whose software reset leaves the link down, restarts auto-negotiation through MDIC (PHY
address 1, bounded waits; a PHY that never answers fails init with `phy_timeout`).

## Limits and frames
`card` takes 8 KB from the page heap at `start()` and 255 buffers from its pool, until
`shutdown()`. It looks at the card once a second while a receive waits or a frame is out;
without an interrupt it is polled every 100 µs then. A broken card holds the core for 1.5
seconds at most. `nic_device` allocates nothing. DMA memory for the rings
(`memory_needed(rx_ring, tx_ring)`: 16 bytes per descriptor, 128-byte aligned) and the
receive pool are supplied by the caller. Fixed limits: rings of 8 to `max_ring` (256)
descriptors, a multiple of 8; sent frames of 1 to 1514 bytes without FCS, 1518 with an
802.1Q tag the stack wrote (no jumbo frames, no VLAN tag insertion); receive buffers of
2048 bytes; register waits bounded by `reset_polls` (one million reads),
`master_disable_polls`, `mdic_polls` and `queue_enable_polls` (100,000 each). No
coroutines: receive is an awaiter and takes no frame.

## Known hazards
- **DMA coherency is required** (decision 0018; `static_assert` on the domain's
  `coherent`). The rings are shared with the device by ordinary stores, ordered with
  `hal/barrier`'s outer-shareable barriers (decision 0095: a `dma_wmb` before each tail,
  a `dma_rmb` after DD and before a slot goes back); a non-coherent domain would need
  uncached ring memory.
- **Real cards need more than QEMU's.** The driver waits for bus mastering to stop and for
  CTRL.RST to clear, which is all that QEMU models. Linux's drivers do more for these
  chips, and this one does none of it (the list is from memory, to be checked against the
  datasheets when a card does not work): 10 ms before the reset; the EEPROM's auto-read
  awaited after it (a MAC address read too early shows as `no_mac`); 25 ms after it on the
  82574L; the semaphore that the PHY shares with a management controller; the errata's
  bits (82574L: TXDCTL 22, TARC0 26, CTRL_EXT 22, GCR 22, CTRL 29, GCR2 0); and the power
  states L0s and L1 of the 82574L's link off, with which it can hang. No real NIC has run
  this driver.
- **A stray done bit on a frame in flight is believed.** A device that writes DD on a
  transmit descriptor before it has read the buffer gets the buffer reclaimed under it
  (the descriptor ring has no generation); only a device breaking the datasheet's
  write-back order does this.
- **Spares wait for the next poll.** When the DMA domain refuses every receive buffer,
  nothing interrupts: reception resumes at the next `poll()`, which another event (a timer,
  a send) must bring.
- **Little-endian CPUs only** (checked at compile time).
- **A firmware driver left running is untested.** The QEMU tests attach the NIC with
  `romfile=`, so no UEFI driver (an Intel UNDI) runs the device; one that left it
  receiving past ExitBootServices could write frames into boot-services memory the
  platform reuses before `init`'s reset. Untested here; phase 15 checks it on a real
  NIC with its option ROM.

## Not supported
Multiple queues and RSS, checksum and segmentation offload (`capabilities()` reports
none; receive checksum bits are not reported to the stack), VLAN tagging and filtering,
jumbo frames, receive address filters beyond address 0 and multicast filtering (the
device runs multicast promiscuous: RCTL.MPE, so mDNS and neighbour discovery arrive),
packet split and header split, interrupt throttling (EITR/ITR left at reset), timestamps
(IEEE 1588), SR-IOV (82576 virtual functions), wake-on-LAN, NVM access, flow control
settings beyond the reset defaults, the 82574L's extended and packet-split descriptors,
the 82576's legacy descriptors (QEMU's igb does not model them), MSI and INTx interrupts.

## Verification
- `e1000_test`: every case on both chips against register models written from the 82574
  and 82576 datasheets (`vtr/e1000/testing/sim_nic.hpp`), which record any access or ring
  rule the hardware refuses: init and its every failure, polled mode, the shared packet
  contract, ring wrap and full rings, receive errors and forged write-backs, DMA refusals,
  small caller leases, the interrupts and link changes, shutdown with buffers in flight, a
  removed device (STATUS all ones), and the PCI probe.
- `e1000_card_test`: 26 cases of `card` over `sim_pc`, 12 of them on each chip: nobody
  there, a start that fails half way, no interrupts, a line that never fires or that two
  cards share, a card pulled out or reset while it receives or sends, cancellation and
  shutdown.
- `e1000_writeback_fuzz`: a hostile device; every buffer and mapping comes back.
- QEMU (`kvm-x86_64`): `m1_uefi_e1000e` and `m1_uefi_igb` run the web application with a
  link flap; the simulated twins `m1_sim_e1000e` and `m1_sim_igb` run its link fault
  matrix on each chip. `guides_e1000_qemu` boots the usage guide's program on both.

Per-test evidence is in `tests/README.md`; the mutation specs, each killed by
`e1000_test`, are in `tests/mutations.json`.

## Benchmarks
`benchmarks/e1000_bench.cpp`: receive (64 and 1514 bytes) and transmit-and-reclaim (64
bytes) per chip against the register models, the model's own work included. No numbers
yet: on 2026-12-11 the shared machine stayed at a load of 25 to 40 with other sessions'
builds, and `tools/bench/collect.py e1000_bench` refused to measure. Reproduce with that
command on a quiet machine.

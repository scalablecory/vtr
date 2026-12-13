# e1000

Status: experimental (0.1.0). Decisions 0025, 0039, 0060.

Drivers for two Intel gigabit Ethernet controllers, independent of any platform: the
82574L (QEMU `e1000e`) and the 82576 (QEMU `igb`). One driver, `nic_device<Bus, Dma,
Chip>`, holds the rings, buffer ownership, the receive awaiter and the statistics; a chip
type holds what differs: the queue registers, the descriptor formats (legacy on the
82574L, advanced on the 82576) and the MSI-X wiring. The driver reaches the registers
through a `regs::bus` (BAR0 mapped, or a register model) and maps buffers through the
device's `machine::dma_domain` (decision 0039).

- `vtr/e1000/nic.hpp`: `nic_device`, `nic_config`, `nic_stats`, `init_error`, the common
  registers.
- `vtr/e1000/e1000e.hpp`: `e1000e_chip`, `e1000e_device<Bus, Dma>` (82574L, PCI device
  0x10d3).
- `vtr/e1000/igb.hpp`: `igb_chip`, `igb_device<Bus, Dma>` (82576, PCI device 0x10c9).
- `vtr/e1000/pci.hpp`: `pci_function`: BAR0 mapped through the host bridge, memory
  decoding and bus mastering on, the MSI-X table mapped and enabled; `set_msix(entry,
  message)`.

Each device is an `io::packet_device` and an `io::event_source`. Why one component with a
chip type rather than two drivers (decision 0060): the two controllers share the register
model of the e1000 family (CTRL, STATUS, MDIC, ICR/IMS, RCTL/TCTL, receive address 0) and
the whole ring discipline; what differs is a page of register offsets, two descriptor
layouts and the interrupt routing. An image names one chip, and the other's code is not
instantiated: `m1_footprint_uefi_e1000e` and `m1_footprint_uefi_igb` check that each web
application image holds its own chip alone and no virtio-net.

Example: `examples/e1000_example.cpp` (both drivers over the register models).

Untrusted input: what the device writes back (receive descriptors' status, errors and length; transmit descriptors' done bit), fuzzed by `e1000_writeback_fuzz`
Footprint gate: `e1000_footprint`, `m1_footprint_uefi_e1000e`, `m1_footprint_uefi_igb`

## Files

Header-only.

- `include/vtr/e1000/nic.hpp`: `nic_device`, the common driver (one receive and one
  transmit ring) over a register bus, a DMA domain and a `chip`; `nic_config`,
  `nic_stats` and `init_error`.
- `include/vtr/e1000/e1000e.hpp`: `e1000e_chip` and `e1000e_device`, the 82574L's
  register layout, legacy descriptors and MSI-X wiring.
- `include/vtr/e1000/igb.hpp`: `igb_chip` and `igb_device`, the 82576's advanced
  descriptors, queue enables and MSI-X wiring.
- `include/vtr/e1000/pci.hpp`: `pci_function`: BAR0 and the MSI-X table mapped, memory
  decoding and bus mastering enabled.

## Ownership and lifetime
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
be written.

## Cancellation
A canceled receive completes with `error::canceled` at the next `poll()`; its lease is
returned to the caller. One receive waits at a time: a second while one waits completes
at once with `error::no_buffer_space` and its lease, the first staying the waiter.

## The rings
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

## Interrupts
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

## Link
`link_up()` is STATUS.LU as of init or the last `link_changed()`, which the composition
calls on the link interrupt; the UEFI web application forwards it to DHCP and mDNS as it
does for virtio-net. Init sets CTRL.SLU, clears forced speed and duplex, and on the 82576,
whose software reset leaves the link down, restarts auto-negotiation through MDIC (PHY
address 1, bounded waits; a PHY that never answers fails init with `phy_timeout`).

## Limits and frames
None allocated. DMA memory for the rings (`memory_needed(rx_ring, tx_ring)`: 16 bytes per
descriptor, 128-byte aligned) and the receive pool are supplied by the caller. Fixed
limits: rings of 8 to `max_ring` (256) descriptors, a multiple of 8; frames of 1 to
`max_frame` (1514) bytes without FCS (no jumbo frames, no VLAN tag insertion); receive
buffers of 2048 bytes; register waits bounded by `reset_polls` (one million reads),
`master_disable_polls`, `mdic_polls` and `queue_enable_polls` (100,000 each). No
coroutines: receive is an awaiter and takes no frame.

## Known hazards
- **DMA coherency is required** (decision 0018; `static_assert` on the domain's
  `coherent`). The rings are shared with the device by ordinary stores, ordered with
  `hal/barrier`'s outer-shareable barriers (decision 0095: a `dma_wmb` before each tail,
  a `dma_rmb` after DD and before a slot goes back); a non-coherent domain would need
  uncached ring memory.
- **No settle time after reset.** The driver waits for CTRL.RST to clear, as QEMU models
  it, and for bus mastering to stop before it; the datasheets' settle delays after a reset
  (and the 82576's EEPROM auto-read completion, which QEMU does not model) are not waited
  for. Phase 15 checks them on a real NIC.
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
Mutation specs: `tests/mutations.json` (`tools/mutate.py --spec`; the DMA barriers).
`tests/e1000_test.cpp`, every case on both chips against register models
(`tests/sim_nic.hpp`, written from the 82574 and 82576 datasheets: register access
semantics with a recorded fault for an undeclared offset, a wrong width or the wrong
direction, CTRL.RST, GIO master disable, MDIC to the PHY, the MSI-X interrupt causes and
masks with EIAC as QEMU models them, the descriptor rings with DMA checked against the
driver's mappings, and rule checks: ring registers changed while enabled, RDLEN not a
multiple of 128, a tail past the ring, a malformed transmit descriptor). Cases: the init
register sequence; polled mode; init failures (a reset that never clears, no valid MAC,
bad ring sizes and vectors, an empty pool, unmappable or misaligned ring memory, bus
mastering that never stops, a PHY that never answers or errs, a queue that never
enables); the shared packet contract (`io/testing/packet_contract.hpp`), case by case;
rings of 8 wrapping in both directions; a full receive ring; receive errors, frames over
several descriptors and bad lengths dropped with their buffers reposted; done bits on
descriptors the device does not hold ignored; a full transmit ring; DMA refusals on both
paths; small caller leases; receive interrupts re-armed and none for transmit; link
changes on their own vector, each acknowledged; shutdown with buffers in flight and a
waiting receive; a reset that sticks at shutdown panics; the PCI probe (BARs, MSI-X
table, refusals). `e1000_writeback_fuzz` drives a hostile device (forged write-backs,
stray done bits, split frames, a stalled ring, refused mappings, link flaps) and checks
that every buffer and mapping comes back (a 300 s campaign, 2026-12-11: 529,876 runs,
1249 edges, clean). On QEMU: `m1_uefi_e1000e` and `m1_uefi_igb`
(preset `kvm-x86_64`): the web application gets its address by DHCP, answers mDNS, HTTP
and ping, and reports a link flap through the QEMU monitor, confirming its lease after.

Mutations killed (`tools/mutate.py`, each `[killed]` by `e1000_test`, 2026-12-11):
- receive: reading a write-back where no buffer is posted (the `rx_next_ != rx_tail_`
  bound dropped); accepting a frame without EOP; not dropping its continuations;
  delivering a frame with a receive error; accepting length 0; bounding the length by
  64 KiB instead of the buffer; not writing RDT after a refill; on either chip, ignoring
  the receive error bits (mask 0);
- transmit: reclaiming past the frames in flight (the `tx_clean_ != tx_tail_` bound
  dropped);
- interrupts: not re-arming after taking frames (in the driver, and the 82574L's IMS
  write alone); no EIAC on either chip; no GPIE MSI-X mode on the 82576; not clearing
  ICR.LSC (82576) or ICR.LSC and Other (82574L) when acknowledging a link change;
- setup: no auto-negotiation restart on the 82576; no multicast promiscuous mode.

The simulated twins `m1_sim_e1000e` and `m1_sim_igb` (and their `_stats` forms) run the
web application's link fault matrix on each chip over the same models.

## Benchmarks
`benchmarks/e1000_bench.cpp`: receive (64 and 1514 bytes) and transmit-and-reclaim (64
bytes) per chip against the register models, the model's own work included. No numbers
yet: on 2026-12-11 the shared machine stayed at a load of 25 to 40 with other sessions'
builds, and `tools/bench/collect.py e1000_bench` refused to measure. Reproduce with that
command on a quiet machine.

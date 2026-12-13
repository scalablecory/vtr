# dwc2

Status: experimental (0.1.0). Decision 0070.

A driver for the Synopsys DesignWare USB 2.0 OTG controller (DWC2) as a USB host: the
BCM2835/6/7's USB on the Raspberry Pi 1 to 3, Zero and Zero 2 W, and QEMU's `raspi3b`.
`dwc2::host<Bus, Dma>` is a `usb::host_controller` and `usb::root_hub` (`libraries/platform/usb`),
so the USB core's enumeration and class drivers (CDC-ECM) run over it. It is not a device
(gadget) driver and does not use the core's slave (FIFO) mode or descriptor DMA.

- Core soft reset, forced host mode, FIFO sizing and flushes, each wait bounded.
- The root port: connection, speed, reset, enable, overcurrent; port loss (a detach, or
  the port disabled while connected) fails running transfers, without waiting past
  `halt_polls` for a channel that does not report its halt.
- Control (SETUP, data, status), bulk and interrupt transfers, one per host channel, the
  rest queued in order per pipe.
- Data toggles from the packets each stage moved; cancellation by channel halt.
- Every buffer mapped through the DMA domain for its stage (cache maintenance on a
  non-coherent domain); a per-channel bounce buffer for unaligned stages.

Entry points: `init(bus, dma)`, `port()`, `set_port_reset(bool)`, `submit(transfer&)`,
`poll()`, `shutdown()`, `stats()`. The composition binds the core's interrupt and calls
`poll()` when it fires (a level-triggered line is re-armed after it).

Untrusted input: what the core reports at the end of a stage (HCINT, HCTSIZ's remaining size and packets), fuzzed by `dwc2_channel_fuzz`
Footprint gate: `dwc2_footprint`

## Files

- `include/vtr/dwc2/dwc2.hpp`: register offsets and bits, `host`, `host_stats`,
  `init_error`.
- `tests/sim_dwc2.hpp`: the register model (host mode, buffer DMA) over
  `regs::sim_space` with `usb::testing` functions on its port, and `host_dma`, a DMA
  domain with 32-bit bus addresses that checks every device access against live mappings.

## Ownership, cancellation, allocation

A transfer's lease is mapped when its stage starts and unmapped when its channel halted;
the completion (from `poll()`) hands it back. A cancellation writes CHDIS and completes
the transfer with `canceled` at the halt, when the core has let go of the buffer; the
channel is then pointed at nothing (HCTSIZ and HCDMA cleared), because QEMU's model keeps
servicing a halted channel's last request. Nothing allocates; each channel owns a 64-byte
buffer (SETUP packet, zero-length stages) and a 2048-byte bounce buffer inside the
`host` object (18 KiB for 8 channels).

## Limits and frames

- At most 16 channels (the core reports its count in GHWCFG2; the BCM283x has 8).
- A transfer of at most 2^19 - 1 bytes and 1023 packets: a bulk or interrupt IN asks
  for at most that (65472 bytes at 64-byte packets) whatever its lease's room; an OUT
  longer fails with `invalid_argument`. An unaligned stage at most 2048 bytes (else
  `invalid_argument`).
- A control IN's data stage is programmed as whole packets; a device that sends past
  wLength inside the last one is cut to wLength (`control_overruns`).
- DMA addresses are 32 bits; a domain that maps above 4 GiB is refused at `init`
  (`no_memory`).
- Init's register waits poll at most `reset_polls` (10^6) times each; the halt of a
  channel after a port loss, and of every channel at `shutdown()`, at most `halt_polls`
  (10^5) HCINT reads.
- No coroutine frames: the driver is callback-driven; `usb::submit` is an awaiter.

## Known hazards

- A channel halted for a cancellation while the port is up is waited for without a
  bound: the device may still write its buffer until the halt. A core that never halts
  such a channel keeps the transfer (and its lease) forever; the request deadlines above
  it cannot help, since their cancel is the same halt.
- After a port loss, and at `shutdown()`, a channel that does not report its halt within
  `halt_polls` reads is given up (`halt_timeouts`) and its buffer given back: with the
  port gone no transaction moves data (Linux's dwc2 does not wait either). The channel
  is not reused while HCCHAR.CHENA still reads set. On silicon a core still mid-DMA at
  that moment (the last packet before the loss) is the residual risk; it is unverifiable
  before phase 15.
- A transfer canceled while the core is mid-packet completes at the halt; on silicon the
  core may finish the packet first, which the toggle accounting covers (it counts the
  packets the channel reports moved).
- The register model encodes the same reading of the core as the driver; QEMU's
  `raspi3b` (`kernel_usb_raspi3b_qemu`) is the independent check, a Pi in phase 15.

## Not supported

Split transactions (full- and low-speed devices behind a high-speed hub), isochronous
transfers, high-bandwidth endpoints, descriptor DMA, slave mode, device mode, OTG role
switching (HNP, SRP), suspend and resume, the core's power gating.

## Verification
Mutation specs: `tests/mutations.json` (`tools/mutate.py --spec`; the DMA barriers).

`dwc2_test` (linux-gcc, linux-clang, linux-asan): every case runs over the register model
and fails on any register access the core would refuse, any device rule broken (a
channel re-enabled while running, a misaligned HCDMA, a status stage the wrong way, an
access outside the stage's mapping), any data toggle out of step, and any mapping left
behind. The shared packet contract runs for CDC-ECM over the driver. The
`dwc2_channel_fuzz` target feeds hostile halt status (HCINT, HCTSIZ) to running channels
and checks that no transfer reports more than it asked for (a control read: wLength).
The model also checks HCCHAR.LSPDDEV against the device's speed and restarts an
endpoint's toggle at CLEAR_FEATURE(ENDPOINT_HALT), as a device does.
Over the driver, the ECM transmit deadline (review P13BU-12: a function that NAKs its
OUT data for good, the running send's channel halted at the deadline, and with CHDIS
ignored the slot and the mapping kept until the channel completes) and recovery after a
loss (P13BU-11: the device detached mid-transfer, the supervisor re-enumerating it; a
teardown that waits for a channel that does not halt, and a restart refused meanwhile).
On QEMU raspi3b: `kernel_usb_raspi3b_qemu` and the Pi compositions (`platforms/rpi-3b`,
`platforms/rpi-zero-2w`).

Mutations (`tools/mutate.py` on `include/vtr/dwc2/dwc2.hpp`, each `[killed]` by
`dwc2_test` with the filter given):
- the toggle not flipped after an odd packet count (`data toggles`);
- `park` writing nothing (`canceled receive`);
- a lost port not marked `lost` (`detached device`);
- unaligned stages not bounced (`bounce buffer`);
- `halt` writing CHDIS to a channel that stopped (`port lost after a transfer completed`);
- a halt taking precedence over a completed bulk transfer (`completes as it is canceled`);
- in `cdc_ecm.hpp`, SET_CONFIGURATION sending the scratch lease's bytes (`ECM comes up`);
- review fixes (`plan/reviews/2026-12-12-p13b-usb-rpi.md`): a control IN not cut to
  wLength (`review P13BU-6`); a bulk IN not capped at 1023 packets (`review P13BU-7`);
  no bound on the halt after a port loss, and a given-up channel reused while it reads
  enabled (`review P13BU-9`); a connected but disabled port taken as healthy (`review
  P13BU-10`); `reap_canceled` not called (`canceled while every channel is busy`);
  HCCHAR.LSPDDEV never set (`low-speed device`).

## Benchmarks

`dwc2_bench`: a 1514-byte frame out and in, and a zero-length OUT stage, over the
register model (driver plus model, a ceiling, not a board's number). Numbers to be
recorded on a quiet machine.

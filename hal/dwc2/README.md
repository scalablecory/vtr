# dwc2

Status: experimental (0.1.0). Decisions 0070 and 0231.

Names: target `vtr::dwc2`, include `<vtr/dwc2/...>`, namespace `vtr::dwc2`.

A driver for the Synopsys DesignWare USB 2.0 OTG controller (DWC2) as a USB host: the
BCM2835/6/7's USB on the Raspberry Pi 1 to 3, Zero and Zero 2 W, and QEMU's `raspi3b`.
`dwc2::host<Bus, Dma>` is a `usb::host_controller` and `usb::root_hub`
(`libraries/platform/usb`), so the USB core's enumeration and class drivers run over it.
It is not a device (gadget) driver and does not use the core's slave (FIFO) mode or
descriptor DMA. [USAGE.md](USAGE.md) shows it in use.

- Core soft reset, forced host mode, FIFO sizing and flushes, each wait bounded.
- The root port: connection, speed, reset, enable, overcurrent; port loss (a detach, or
  the port disabled while connected) fails running transfers, without waiting past
  `halt_polls` for a channel that does not report its halt.
- Control (SETUP, data, status), bulk and interrupt transfers, one per host channel, the
  rest queued in order per pipe.
- Data toggles from the packets each stage moved; cancellation by channel halt.
- Every buffer mapped through the DMA domain for its stage (cache maintenance on a
  non-coherent domain); a per-channel bounce buffer for unaligned stages, and for a read
  into cache lines that the lease does not own.
- As an option, split transactions: full- and low-speed devices behind a high-speed hub.

API: `vtr/dwc2/dwc2.hpp` (`host`, `host_stats`, `init_error`) and `vtr/dwc2/splits.hpp`
(`host<splits<Bus>, Dma>`, `split_stats`); the contracts are in their comments. The
composition binds the core's interrupt and calls `poll()` when it fires (a level-triggered
line is re-armed after it). A Raspberry Pi's port, whole and started by one call, is
`usb_port` of [`raspberry-pi`](../raspberry-pi/README.md).

Untrusted input: what the core reports at the end of a stage (HCINT, HCTSIZ's remaining size and packets), fuzzed by `dwc2_channel_fuzz`
Footprint gate: `dwc2_footprint`

## Files

- `include/vtr/dwc2/dwc2.hpp`: register offsets and bits, `host`, `host_stats`,
  `init_error` with its words (`describe`), declared with their contracts.
- `include/vtr/dwc2/detail/dwc2_impl.hpp`: the bodies of `host`'s member functions.
- `include/vtr/dwc2/detail/doubt.hpp`: whether an interrupt read that failed lost a packet
  (decision 0277).
- `include/vtr/dwc2/splits.hpp`: `splits`, the bus type that selects split transactions,
  what a host then keeps, and how it goes about them.
- `include/vtr/dwc2/detail/splits_impl.hpp`: the bodies of their member functions.
- `include/vtr/dwc2/testing/sim_dwc2.hpp`, for this library's tests and a program's own
  (bodies in `include/vtr/dwc2/testing/detail/sim_dwc2_impl.hpp`): the register model
  (host mode, buffer DMA) over `regs::sim_space` with `usb::testing` functions on its
  port, and `host_dma`, a DMA domain with 32-bit bus addresses that checks every device
  access against live mappings.
- `include/vtr/dwc2/testing/sim_tt.hpp`: its model of a high-speed hub's transaction
  translator.
- `tests/line_dma.hpp`: `host_dma` as a domain that is not coherent, which loses what the
  device writes into a cache line shared with a neighbour.
- `tests/dwc2_test.cpp`, `tests/dwc2_split_test.cpp`: the driver without and with splits.
- `tests/split_bed.hpp`: the hub with its devices that the tests of splits stand on.

## Ownership, cancellation, allocation

A transfer's lease is mapped when its stage starts and unmapped when its channel halted;
the completion (from `poll()`) hands it back. A cancellation writes CHDIS and completes
the transfer with `canceled` at the halt, when the core has let go of the buffer; the
channel is then pointed at nothing (HCTSIZ and HCDMA cleared), because QEMU's model keeps
servicing a halted channel's last request. Nothing allocates; each channel owns a 64-byte
buffer (SETUP packet, zero-length stages) and a 2048-byte bounce buffer inside the
`host` object (35 KiB: it has room for the 16 channels a core may report).

## Limits and frames

- At most 16 channels (the core reports its count in GHWCFG2; the BCM283x has 8).
- A transfer of at most 2^19 - 1 bytes and 1023 packets: a bulk or interrupt IN asks
  for at most that (65472 bytes at 64-byte packets) whatever its lease's room; an OUT
  longer fails with `invalid_argument`. A stage through the bounce buffer moves at most
  2048 bytes: a bulk or interrupt IN asks for no more, an OUT or a control data stage that
  is longer fails with `invalid_argument`.
- A control IN's data stage is programmed as whole packets; a device that sends past
  wLength inside the last one is cut to wLength (`control_overruns`).
- DMA addresses are 32 bits; a domain that maps above 4 GiB is refused at `init`
  (`no_memory`).
- Init's register waits poll at most `reset_polls` (10^6) times each; the halt of a
  channel after a port loss, and of every channel at `shutdown()`, at most `halt_polls`
  (10^5) HCINT reads.
- With splits: packets of at most 64 bytes; an endpoint whose packet size is no multiple of
  4 moves one packet a transfer (a longer OUT fails with `invalid_argument`); three
  failures of one packet in a row end the transfer; a canceled packet that the hub has is
  waited for at most `split_drain_microframes` (10 ms), and the hub's answer to
  Clear_TT_Buffer at most `split_clear_microframes` (50 ms). They cost an AArch64 image
  about 5.9 KB of code and 1216 bytes in the `host` object.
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
- **On another chip than the BCM2835 to BCM2837, give `init` its burst bits.** GAHBCFG bits
  4:1 are the chip's. Those have there a "Wait for all outstanding AXI writes to complete
  before signalling (internally) that DMA is done" (BCM2835 ARM Peripherals, 15.2), which
  is the default; without it an IN could complete with its last bytes not yet in memory.
  Elsewhere they are Synopsys's burst type, often `bits::gahbcfg_hbstlen_incr4`. QEMU
  ignores them, so only the register model shows the difference.
- **Splits have run on the register model only.** QEMU's DWC2 ignores HCSPLT and its hub is
  full speed, so there is no independent check before a Pi.
- **A split that is waited for costs an interrupt each microframe** (8,000 a second), and an
  idle bulk read through a hub a retry each frame: the driver repeats a NAK, not the core.
- **A late interrupt handler loses an interrupt endpoint's packet**: more than two
  microframes (250 us) late, and the hub has dropped it. The read ends with `io_failure`
  and is counted (`late`), with the pipe `in_doubt` (decision 0277): if the device had
  sent a packet, its next one has the wrong data PID and is dropped too, with the same
  error; if it had not, the next one comes as it should. What each reader makes of it: a
  line of `usb::any_scanner` is given when nothing of it was lost, and told as damaged
  otherwise; a key of `usb::keyboards` may be missing (`hid::keyboard` counts `doubts` and
  `read_errors`); `usb::hub_watcher` looks again, since the hub keeps its change bits
  until they are cleared; `cdc::ecm_device` counts `notify_errors`, and its word of the
  cable may be old until the next one. An overrun of the frame (`frame_overruns`) is told
  the same way, since the core does not say whether the device was asked.
- **A report that a hub gives in two parts may come short.** A hub may answer with the
  first part (PID MDATA) when the packet crosses a microframe's end. The driver ends the
  read there, as Linux's and FreeBSD's do. `hid::keyboard` counts a short report
  (`bad_reports`), so a scanned line is told as damaged and never given wrong; a
  keyboard's key is missing. Whether the core hands over such a part, only a Pi can show.
- **A packet given up may keep the hub's buffer** (`uncleared`): the driver has the hub drop
  it (Clear_TT_Buffer), but a hub that refuses, or takes longer than 50 ms, is left as it
  is. One with a single buffer then refuses the other devices' requests until it is reset.
  The device may have seen the packet, so its endpoint's data toggle can be out of step.
- **More interrupt endpoints than fit a frame are not shared out**: the ones on the lower
  channels go first (`deferred` counts what waited). A bulk or control packet that the hub
  is sending to a slow device can still make an interrupt packet late.

## Not supported

Isochronous transfers, high-bandwidth endpoints, a schedule of a hub's periodic traffic from
frame to frame, a hub set to one transaction translator for each port, descriptor DMA, slave
mode, device mode, OTG role switching (HNP, SRP), suspend and resume, the core's power gating.

## Verification
- `dwc2_test` (linux-gcc, linux-clang, linux-asan): every case runs over the register
  model, which fails on any access the core would refuse, any device rule broken, any
  data toggle out of step and any mapping left behind. It covers enumeration, control,
  bulk and interrupt transfers, cancellation, port loss and the bounded halts, the
  bounce buffer, low-speed devices, the packet contract for CDC-ECM over the driver, the
  ECM transmit deadline and recovery after a loss.
- `dwc2_split_test` (the same presets): CDC-ECM and a boot keyboard behind a high-speed
  hub, a hub that is slow, busy, silent or unplugged, seven keyboards on one hub, and the
  packets a hub is told to drop.
- `dwc2_doubt_test` (the same presets), 6 cases: what a reader knows after a read that
  failed, for each thing that the device may have done, and each order of three.
- `dwc2_next_port_test` (the same presets): an enumeration behind a hub that ends early in
  every way, then the next port's.
- `dwc2_root_watch_test` (the same presets), 2 cases: `usb::root_watcher` on the root port.
- `dwc2_sockets_test` (the same presets; four shards), 4 cases: the contract of
  `usb::sockets` and `usb::stick`.
- `dwc2_storage_test` (the same presets), 8 cases: a USB stick (`usb::msc::disk`): the block
  contract, requests of more than one channel program, a stick pulled out, a lost status;
  and reads into shared and whole cache lines without coherence.
- `dwc2_channel_fuzz`: hostile halt status (HCINT, HCTSIZ) for running channels, with
  splits and without; no transfer reports more than it asked for.
- QEMU raspi3b: `kernel_usb_raspi3b_qemu`, `kernel_usb_kbd_raspi3b_qemu`,
  `kernel_usb_kbd_hub_raspi3b_qemu`, `kernel_usb_hotplug_raspi3b_qemu`,
  `kernel_usb_storage_raspi3b_qemu`, `kernel_usb_storage_hub_raspi3b_qemu`, the guide's
  code by `kernel_guides_usb_qemu`, and the Pi
  compositions (`platforms/rpi-3b`, `platforms/rpi-zero-2w`), none of which makes a split
  transaction.

Per-test evidence is in `tests/README.md`; the mutation specs, each killed, are in
`tests/mutations.json` and `tests/split_mutations.json`.

## Benchmarks

`dwc2_bench`: a 1514-byte frame out and in, and a zero-length OUT stage, over the
register model (driver plus model, a ceiling, not a board's number). Numbers to be
recorded on a quiet machine.

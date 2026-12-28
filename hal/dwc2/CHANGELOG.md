# Changelog: dwc2

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- An interrupt read that fails says whether a packet may have been lost, and the next one
  settles it (`usb::pipe::in_doubt`, decision 0277). A packet that the device sends once
  more, since it did not hear that it was taken, is no error any more: its read ends as
  one that brought nothing. A pipe begins in doubt, and does so again after a halt. A read
  that overran its frame ends with `io_failure`, no longer with `timed_out`. Known hazard:
  "A report that a hub gives in two parts may come short".
- The register model has `miss_acks`, `overrun_acks` and `keeps_toggles`. Its hub forgets
  an interrupt packet at its time, whoever asks for it, resets what is behind a port, and
  sends a control packet that failed again by itself.
  Usage guide unchanged: its programs read through `usb`'s drivers, which know this.
- Fixed: with splits, an interrupt IN packet that was lost between the hub and the
  controller was passed over in silence, and the read gave the one after the next. A key
  or a digit of a scanned number was missing with no error. The read ends with
  `io_failure` now, and so does the next one, whose packet the core throws away. It adds
  104 bytes of code to a program with splits.
- `describe(init_error)`: why the controller does not start, in words for the person who
  runs the program. Its codes can be thrown (`to_errc`, `domain_of`), which
  `raspberry-pi`'s `usb_port` does.
- The register model is public, for a program's own tests:
  `vtr/dwc2/testing/sim_dwc2.hpp`. Its port loses the device while it has no power.
- Fixed: `shutdown()` left the port enabled where the controller does not disable it with
  its power, as on QEMU. The next start then found a device that nobody had reset, and
  `usb::sockets` panicked.
- `USAGE.md`, a usage guide whose examples run in the tests: `dwc2_first`, `dwc2_keys`,
  `dwc2_faults`, and `dwc2_pi`, booted on QEMU's Pi 3. They replace the one before.
- Fixed: on the BCM2835 to BCM2837 an IN could complete before its last bytes were in memory,
  and bursts were of one word: GAHBCFG bits 4:1 were written as Synopsys defines them, and
  that chip has its own (a wait for its writes, and an inverted burst length). `init` writes
  that chip's now. Known hazard, new: "On another chip than the BCM2835 to BCM2837, give
  `init` its burst bits"; a caller on one passes `bits::gahbcfg_hbstlen_incr4` to keep what
  it had.
- Fixed: over a domain that is not coherent, an IN into a buffer that shares a cache line
  with a neighbour could lose received bytes behind a success. It goes through the bounce
  buffer now. A bulk or interrupt IN whose buffer cannot be used directly asks for at most
  2048 bytes; a misaligned one for more was refused before.
- Fixed: the next transfer of a pipe could start on the bus before the failure of the one
  before it was delivered. A failed transfer now keeps its pipe until then.
- A failed OUT says whether the device may have taken a packet of it
  (`usb::transfer::untouched`); one through a split always may.
- Splits: the hub is told to drop a bulk or control packet that was given up
  (Clear_TT_Buffer), and an interrupt packet waits until its hub has time for it in the
  frame. New in `split_stats`: `cleared`, `uncleared`, `deferred`; `abandoned` also counts
  packets whose start splits got no answer. A low-speed endpoint of more than 8 bytes is
  refused. Hazards: a packet given up may keep the hub's buffer, if the hub refuses to drop
  it; more interrupt endpoints than fit a frame are not shared out.
- `splits.hpp`: `host<splits<Bus>, Dma>` reaches full- and low-speed devices behind a
  high-speed hub (decision 0231). A `host<Bus, Dma>` has nothing of it. Hazards: splits
  have run on the register model only; a split that is waited for costs an interrupt each
  microframe; a late interrupt handler loses an interrupt endpoint's packet; a packet given
  up may keep the hub's buffer.
- Fixed: an IN into a lease that holds bytes already is mapped both ways. A domain that is
  not coherent (the BCM283x's) could lose those bytes.
- `dwc2.hpp` keeps the declarations and their contracts; the member functions' bodies
  moved, unchanged, into `detail/dwc2_impl.hpp`, which it includes. No change in
  behaviour or API.
- DMA ordering through `hal/barrier` (decision 0095): a stage's buffer before the
  channel enable (`dma_rmb`, `dma_wmb`) and the halt before the buffer the device wrote
  (`dma_rmb`), which a coherent domain had nothing for. The model checks a `dma_wmb`
  before each channel enable.

## 0.1.0

- First version (phase 13b, decision 0070): the Synopsys DWC2 OTG controller as a USB
  host in buffer DMA mode, a `usb::host_controller` and `usb::root_hub`: core reset and
  host bring-up with bounded waits, the root port, control, bulk and interrupt transfers
  on the host channels with toggles tracked from packet counts, per-stage DMA mapping
  with a bounce buffer for unaligned leases, cancellation by channel halt, port loss and
  shutdown; a register model of the core for tests.
- Review fixes (`plan/reviews/2026-12-12-p13b-usb-rpi.md`): a control IN reports at most
  wLength (`control_overruns`); a bulk IN capped at 1023 packets instead of refused; a
  channel's halt after a port loss and at shutdown waited for at most `halt_polls` reads
  (`halt_timeouts`), the channel kept out of use while it reads enabled; the model checks
  LSPDDEV, resets toggles at CLEAR_FEATURE(ENDPOINT_HALT) and can disable the port or
  freeze a channel.
- Tests for review P13BU-11 and 12 over the register model: sends a function NAKs for
  good time out and their channel halts; a timed-out send keeps its slot until a channel
  that never halts lets go; a teardown waits for the channel, and no restart before it;
  a function unplugged mid-transfer is enumerated and up again under the supervisor.

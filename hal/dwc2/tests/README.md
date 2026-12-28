# dwc2 tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` and, for split transactions, `split_mutations.json` (`tools/mutate.py
--spec hal/dwc2/tests/mutations.json`).

## dwc2_test

`tests/dwc2_test.cpp` (linux-gcc, linux-clang, linux-asan). Every case runs over the
register model (`vtr/dwc2/testing/sim_dwc2.hpp`) and fails on any register access the core
would refuse, any device rule broken (a channel re-enabled while running, a misaligned
HCDMA, a status stage the wrong way, an access outside the stage's mapping), any data
toggle out of step, and any mapping left behind. The model also checks HCCHAR.LSPDDEV
against the device's speed and restarts an endpoint's toggle at
CLEAR_FEATURE(ENDPOINT_HALT), as a device does.

- The shared packet contract runs for CDC-ECM over the driver.
- The ECM transmit deadline: a function that NAKs its OUT data for good, the running
  send's channel halted at the deadline, and with CHDIS ignored the slot and the mapping
  kept until the channel completes.
- Whether a failed OUT was taken in part, for a NAK, a stall, a bus error and a refused
  mapping; and that nothing starts on its pipe before its completion ran.
- Recovery after a loss: the device detached mid-transfer and the supervisor
  re-enumerating it; a teardown that waits for a channel that does not halt, and a
  restart refused meanwhile.

## dwc2_split_test

`tests/dwc2_split_test.cpp`, 43 cases (linux-gcc, linux-clang, linux-asan), over the same
model with a high-speed hub on the root port and `vtr/dwc2/testing/sim_tt.hpp` as its
transaction translator. The model also fails on a full- or low-speed device addressed
without a split, a split that names another hub or port, a complete split of a packet the
hub does not have, an OUT's with data, and an interrupt split outside its microframes.

- Enumeration at full and low speed, behind a second hub too; an address used again behind
  another port, or on the root port once the hub is gone; a high-speed device, whole.
- CDC-ECM frames of six sizes both ways; 26 keys typed at low and at full speed.
- A hub that needs time, has no free buffer, shares its one buffer between two devices, or
  never answers; an idle bulk read asked once a frame.
- Lost start and complete splits, at each stage of a control request; a stall.
- Interrupt reads begun in each of the eight microframes; one fetched too late; five
  faults at each turn of a run of reads, where no report is missing without an
  error; a start split that is not sent; a write whose driver is always too late.
- Cancellation at each of the first 24 microframes, with the hub's buffer free after it; a
  port loss and a shutdown while a channel waits.
- Seven keyboards behind one hub, read from each of the eight microframes: no report is late,
  six low-speed ones fit a frame, and full-speed ones and those of a second hub do not wait.
  The model runs a hub's interrupt packets one after another, with bus times of its own.
- Clear_TT_Buffer after a cancellation, lost answers and a canceled control request; a hub
  that refuses it, never answers it, or is busy with another request; more packets to drop
  than the driver remembers; a reset, a port loss and a shutdown meanwhile.

Only this model covers splits: QEMU's DWC2 ignores HCSPLT.

## dwc2_doubt_test

`tests/dwc2_doubt_test.cpp`, six cases (linux-gcc, linux-clang, linux-asan), over the
same bed (`split_bed.hpp`): whether a reader of a keyboard's endpoint knows that a report
is missing (`usb::pipe::in_doubt`; the table is in decision 0277).

- Each of ten ways in which a read fails, with a report to send and with none, and with
  and without idle reads after it.
- Every order of three of eleven fates of a read, with every choice of which of five reads
  finds a report: 42,592 runs. No report is missing without the reader knowing.
- A device that never changes its data PID, and one that is not where the driver begins,
  after a halt and at the start of a pipe; and on the root port, without a split, a broken
  packet and one that is sent again.

## dwc2_next_port_test

`tests/dwc2_next_port_test.cpp`, two cases (linux-gcc, linux-clang, linux-asan): `usb`'s
next-port contract (`vtr/usb/testing/next_port.hpp`) for two ports of a high-speed hub, with
full-speed devices in splits and with high-speed ones. The controller itself has one root
port, whose reset resets every device. The driver keeps nothing that a failed enumeration
leaves behind but the hub's port that was reset last, which the next reset replaces.

## dwc2_storage_test

`tests/dwc2_storage_test.cpp`: a USB stick (`usb::msc::disk` over `usb`'s stick model) on
the register model: the block contract at high and full speed; a 64 KiB request at full
speed, which has more packets than one channel program; a stick pulled out while it moves
data; a status that never comes, and the recovery after it with every toggle in step.

Over `tests/line_dma.hpp`, a domain that is not coherent: the stick's data goes straight to
the caller's lease; bulk and control reads into shared cache lines lose nothing; one that the
bounce buffer cannot hold comes in parts.

## dwc2_channel_fuzz

`fuzz/channel_fuzz.cpp` feeds hostile halt status (HCINT, HCTSIZ) to running channels and
checks that no transfer reports more than it asked for (a control read: wLength). An
input with a byte after its last whole step drives a host with splits, its pipes behind a
hub.

## dwc2_root_watch_test

`tests/dwc2_root_watch_test.cpp`: `usb::root_watcher`'s contract
(`vtr/usb/testing/root_watch.hpp`) on the core's one port, with one `run()` and with two. A
turn is a microframe while something moves, and up to a millisecond while nothing does.
The mutation entries are in `libraries/platform/usb/tests/root_watch_mutations.json`.

## dwc2_sockets_test

`tests/dwc2_sockets_test.cpp`: the contract of `usb::sockets` and `usb::stick`
(`vtr/usb/testing/sockets.hpp`) on the core's one port, a turn each 125 us. A hub is broken
at every third of its requests, and stopped at every seventh of the moments that the other
controllers' tests try; the time without memory for a task begins every 200 turns (25 ms)
and lasts 600. Each of the contract's four parts is a case and a shard. The mutation
entries are in
`libraries/platform/usb/tests/sockets_mutations.json`.

## QEMU

On QEMU raspi3b: `kernel_usb_raspi3b_qemu`, a keyboard on the root port and behind a hub
(`kernel_usb_kbd_raspi3b_qemu`, `kernel_usb_kbd_hub_raspi3b_qemu`), a stick in both places
(`kernel_usb_storage_raspi3b_qemu`, `kernel_usb_storage_hub_raspi3b_qemu`), and the Pi
compositions (`platforms/rpi-3b`, `platforms/rpi-zero-2w`).

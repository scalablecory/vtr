# usb

Status: experimental (0.1.0). Decision 0070.

The portable half of a USB host: what a class driver and a host controller driver share,
with no controller in it (DWC2 is `hal/dwc2`, xHCI `hal/xhci`). It is the core the Raspberry Pi
compositions use to bring up a CDC-ECM network function, directly on a root port or
behind a hub; it is not a device-side (gadget) stack.

- Chapter 9 setup packets, request builders and descriptor parsers (device,
  configuration walk, interface, endpoint, strings, the MAC address string). Speeds low
  to super; a USB 3 device descriptor's bMaxPacketSize0 of 09h (bcdUSB 3.0 or later) is
  a 512-byte control endpoint (USB 3.2 9.6.1), for xHCI's super speed ports (decision
  0091).
- `usb::transfer`, a callback request a controller completes, and `usb::submit`, the
  awaiter over any `host_controller`.
- `usb::transfer_queue`: pending list, one transfer at a time per pipe, cancellation
  bookkeeping and deferred delivery, for controllers to share.
- Root-port reset and enumeration (address assignment, device descriptor,
  configuration and string reads), every request under a deadline.
- `usb::cdc::ecm_device`: a CDC-ECM function as an `io::packet_device` (bring-up, packet
  filter, link notifications, zero-length packet framing both ways).
- `usb::hub_device`: the hub class (USB 2.0 ch. 11): configuration, port power, port
  status, port reset and disable, so a function behind a hub enumerates like one on a
  root port (`enumerate_port` disables the port of a device that fails).
- `usb::hid::keyboard`: a keyboard in the HID boot protocol (8-byte reports turned into
  press and release events with US-layout characters, a bounded event ring). Reports
  with an error usage (ErrorRollOver, POSTFail, ErrorUndefined) keep the state; a usage
  repeated in one report is one key; interrupt endpoints of 8 to 64 bytes.
- Halted endpoints: the ECM driver and the HID keyboard clear a STALLed endpoint
  (CLEAR_FEATURE(ENDPOINT_HALT)) and restart its toggle at DATA0.
- A transmit deadline: an ECM send the function does not take within `tx_limit` (2 s) is
  canceled, its slot and lease free once the controller completed it (review P13BU-12).
- Loss and recovery (review P13BU-11): `ecm_device::detach` tears a lost function down
  (every transfer in flight completes first), `start` brings it up again (the same MAC
  and segment size only), and `cdc::supervisor` (`recovery.hpp`; also named
  `ecm_supervisor`) watches the function and does both, re-enumerating from the root
  port's reset through a path: `root_path` (the function on the root port) or `hub_path`
  (behind a hub, `hub_path.hpp`). The supervisor takes any device with `ecm_device`'s
  recovery interface (`ready`, `gone`, `detach`, `start`): hal/lan95xx's, behind a
  `hub_path` whose function finder is `lan95xx::function_finder` (`ecm_finder` by
  default), keeps the Pi 3B's LAN9514 up the same way.
- No spin on a full timer heap (finding P13B-C1): the ECM notification read, the
  supervisor's check and retries and the keyboard's read wait with `io::backoff_until`,
  which suspends until a timer can be armed (`exec::executor::wait_timer_room`) instead
  of yielding once (`io::pause_until`, after which each loop went round at once). A
  full heap is not a loss either: `hub_path::present()` takes a port-status request it
  could not time (no_buffer_space) or that was canceled as "present", and asks again at
  the next check.

Untrusted input: descriptors, strings, notifications, hub status and keyboard reports from a USB device, fuzzed by its own target (`usb_descriptor_fuzz`)
Footprint gate: `usb_footprint`

## Files

- `include/vtr/usb/usb.hpp`: speeds, transfer types, setup packets and request
  builders, descriptor parsers and the walker, string and MAC string decoding.
- `include/vtr/usb/host.hpp`: `pipe`, `transfer`, the `host_controller` and `root_hub`
  concepts, request sizing (`in_request_size`, `control_in_room`), the awaiter and
  `submit`.
- `include/vtr/usb/controller.hpp`: `transfer_queue`.
- `include/vtr/usb/enumerate.hpp`: `control`, `reset_root_port`, `enumerate`,
  `read_configuration`, `read_string`, and their timing constants.
- `include/vtr/usb/hub.hpp`: the hub class: `parse_hub_descriptor`,
  `parse_port_status`, port requests and `hub_device` (power, port status, port reset,
  port disable, `enumerate_port`).
- `include/vtr/usb/cdc_ecm.hpp`: CDC and ECM constants, `find_ecm`,
  `parse_notification`, `ecm_device`.
- `include/vtr/usb/hid_keyboard.hpp`: the HID boot keyboard: `find_keyboard`,
  `parse_report`, `to_ascii`, `keyboard` (its model is in `tests/hid_test.cpp`).
- `include/vtr/usb/recovery.hpp`: `find_function` (the ECM function of an enumerated
  device) and `ecm_finder`, `root_path`, `supervisor` (`ecm_supervisor`).
- `include/vtr/usb/hub_path.hpp`: `hub_path`, the function behind a hub on the root port
  (its `Finder` names which function).
- `include/vtr/usb/testing/sim_host.hpp`: hosted test doubles: a host controller over
  simulated functions, a standard function, a CDC-ECM function model and a hub model,
  with faults.
- `tests/usb_test.cpp` (parsers, transfers, enumeration, ECM, hubs, review fixes) and
  `tests/recovery_test.cpp` (the transmit deadline, teardown and recovery) make one
  `usb_test`; `tests/sim_bench.hpp` is the simulated bus they share.

## Ownership, cancellation, allocation

A submitted transfer owns its lease until its completion; the completion hands it back
(`io::completion`). Cancellation through the transfer's token asks the controller to stop
it; the completion still comes, with `canceled`, once the controller no longer touches
the buffer (cancellation is not reclamation). Cancel callbacks only mark the transfer;
completions are delivered from `poll()`, never from inside `submit` or a cancel callback.
Nothing allocates: the queue is intrusive, the ECM driver has `Slots` fixed transmit
slots (default 16) and borrows its notification buffer from itself. That buffer is a DMA
target: it is `dma_line` (64) bytes aligned to 64, so on a non-coherent controller its
cache maintenance meets no field the CPU writes during the transfer (the object is then
64-aligned too). Every other IN buffer is a pool slot (64-aligned, whole lines).
`hub_device`'s requests share one buffer: a request made while another is in flight
fails with `no_buffer_space` (it does not run without a buffer). `hub_device::start` keeps
the lease it is given whatever its result; `stop()` gives it back.

Each ECM send holds a deadline (`T::deadline`, one executor timer per slot in use) and a
cancel source in its slot. At the deadline the transfer is canceled; the slot and its
lease are free only at the transfer's completion, after the controller let go of the
buffer (a channel that does not halt keeps both: `dwc2_test` "keeps its slot").
`detach()` cancels every send, the receives (through a cancel source of the device's that
each receive links to its caller's token), the notification read and a halt clear, and
returns once `in_flight()` is 0; `start()` refuses to run while anything is in flight,
then rebuilds the pipes (toggles at DATA0). No completion of a torn-down function can
reach a restarted one: nothing is resubmitted after detach, and start waits for every
terminal completion.

## Limits and frames

- Control requests time out after `request_limit` (5 s); a deadline that cannot be armed
  (timer heap full) fails the request with `no_buffer_space` rather than waiting
  unbounded. The ECM notification poll, the supervisor and the keyboard count a pause
  they could not time in `timer_failures`; the pause then lasts until a timer leaves the
  heap (`io::backoff_until`), so a full heap delays their next turn, never repeats it at
  once.
- `reset_root_port` waits up to `root_connect_limit` (2 s) for a device to connect
  (looked for every 10 ms), then the 100 ms attach debounce (TATTDB) it must stay
  connected through; then 50 ms in reset and 10 ms of recovery. Enumeration waits 2 ms
  after SET_ADDRESS (USB 2.0 7.1.7.3, 9.2.6.3) and needs a scratch lease of at least
  `scratch_bytes` (64).
- IN transfers ask for whole packets (`in_request_size`); a control IN needs room for its
  length rounded up to packets (`control_in_room`): a controller may write a whole last
  packet. `read_string` needs `control_in_room(ep0, 255)`; ECM's `start` takes a scratch
  lease of 256 bytes or more.
- ECM: frames up to the function's wMaxSegmentSize (clamped to 1514); a receive lease
  needs `receive_room()` (the segment rounded to packets plus one packet, 1600 with
  64-byte packets). Frames of 1 to 13 bytes and empty transfers are dropped and counted;
  an over-long frame is dropped up to its short packet, counted once in `rx_too_long`
  and per transfer in `rx_discarded`; the receive goes on with the next transfer. A frame
  that never ends fails the receive with `message_too_long` after `discard_limit` (64)
  transfers, so a babbling function shows in the counters and the caller's back-off.
- ECM halts: a STALL on the bulk IN is cleared and the receive tried again, once per
  receive (`halts`); a stalled send fails (`tx_errors`) and clears the OUT endpoint's
  halt, the sends queued behind it failing until the clear is done. The notification
  endpoint is cleared by `run`.
- ECM sends: `tx_limit` (`transmit_limit`, 2 s) from `try_transmit`; a frame whose
  deadline (or whose zero-length packet's) cannot be armed is refused with
  `no_buffer_space` (`timer_failures`). Timed-out sends are counted in `tx_timeouts`.
- Teardown: `detach()` waits up to `detach_limit` (1 s), looking every 1 ms, then fails
  with `timed_out` (call it again). While detached, sends and receives fail with
  `not_connected` (so `net::receive_loop` backs off instead of stopping); a restarted
  function with another MAC address or segment size is refused with
  `address_unavailable` (`refused`). `link_changed()` reports an outage shorter than the
  caller's look as a down, then an up.
- Supervisor: looks every `check_period` (250 ms; the root port's state, or a
  GET_PORT_STATUS of the hub port); after a loss it detaches and attempts a bring-up every
  `retry_period` (1 s) until one succeeds, each attempt from the root port's reset (up to
  `root_connect_limit` for a connect). A scratch lease per attempt from its pool
  (`no_scratch` when empty).
- Hub: up to `hub_max_ports` (15) ports; `start` waits twice the hub's power-on time
  plus 100 ms; a port reset is polled `hub_reset_polls` (10) times, 10 ms apart, then
  fails with `io_failure`; it needs a scratch lease of 64 bytes or more.
- Coroutine frames: one per awaited request (`control`, `enumerate`, `read_*`, `start`,
  `detach`) and one for `run`; `receive` is a hand-written awaiter (no frame),
  `try_transmit` is synchronous. The supervisor: one for its `run`, one per look
  (`present`, and `port_status` under it for a hub), and the attempt's while it runs.

## Known hazards

- One bulk IN in flight per `receive()`: a function that sends faster than the host
  receives is throttled by USB flow control (NAKs), not dropped, but throughput is one
  transfer at a time.
- The ECM link state comes from the function's notifications. A function that never
  sends one (QEMU's usb-net reports connected once) is taken as up from `start`.
- The hub's status-change endpoint is not read: a function plugged into another port is
  noticed only through a loss of the watched one (`hub_path` polls the function's port).
- A send cut by its deadline after some of its packets moved leaves a partial frame in
  the function, which it ends at the next frame's short packet: one malformed frame it
  may pass on. A function that NAKs a frame part way and then for 2 s is not expected.
- Every recovery starts from the root port's reset, so a hub port flap re-enumerates the
  hub and every device behind it (simple and leaves no stale address, but slower than
  resetting one port).
- `hub_path::present` takes a failed GET_PORT_STATUS (a CRC error included) as a loss:
  one transient error costs a re-enumeration.
- A function that comes back with another MAC address keeps the network down until the
  original returns (the stack's address cannot change); a function that never returns
  is attempted every `retry_period` for good, each attempt waiting up to 2 s for a connect.
- `detach()` waits for the controller to complete what it canceled: a DWC2 channel
  halted for a cancellation with the port up is waited for without a bound (`hal/dwc2`
  README); the supervisor then retries the detach every second and the function stays
  down.
- The CLEAR_FEATURE(ENDPOINT_HALT) of a stalled receive has no time limit of its own;
  the receive's token, or `detach()`, cancels it.

## Not supported

Hot-plug beyond the recovery of the one function (a second function, a function first
plugged in after the bring-up failed: the compositions stop then), hubs behind hubs in
the compositions (the
class driver allows it; nothing tests it), split transactions over DWC2 (a high-speed hub
with a full- or low-speed function is refused with `unsupported`: on a Pi 3B, whose LAN9514
hub is high speed, only a high-speed function behind it works), low-speed functions behind a
hub over DWC2 (a controller with `translates_transactions`, xHCI, enumerates both:
`xhci_test`), isochronous
transfers, suspend and remote wake-up, device mode, RNDIS, NCM, multiple
configurations in use at once, string languages other than the first offered.

## Verification

`usb_test` (linux-gcc, linux-clang, linux-asan), the `usb_descriptor_fuzz` target with
its seed corpus, the shared packet contract for `ecm_device`, `dwc2_test` over the DWC2
register model, and on QEMU raspi3b the Pi compositions (`platforms/rpi-3b` through
usb-hub, `platforms/rpi-zero-2w`). Recovery is not tested on QEMU: unplugging usb-net
from raspi3b (`device_del`) makes QEMU 11.1.4's DWC2 model assert in `usb_ep_get` on a
channel it still retries after a NAK (`dwc2_work_bh`), whatever the guest does. The
recovery cases run a composition's view (the supervisor, the
notification reader, a receive loop that stops on `closed`, a link watcher every
250 ms) in virtual time with a bound on the loop's turns, so a spin fails them.

Mutations (`tools/mutate.py`, each `[killed]`, test and filter given):
- `cdc_ecm.hpp`: no zero-length packet after a frame of whole packets (`usb_test`,
  `zero-length packet after`); SET_CONFIGURATION with the scratch lease's bytes as its
  data (`dwc2_test`, `ECM comes up`);
- `hub.hpp`: a port reset taken as done at the first poll (`usb_test`, `hub port
  reset`); a port its reset left disabled accepted (`leaves disabled`); a low-speed
  function behind a hub accepted (`low-speed device behind`);
- `hid_keyboard.hpp` (`usb_hid_test`): the phantom state taken as keys (`phantom`); a
  read longer than one packet (`presses and releases`); SET_PROTOCOL asking for the
  report protocol (`boot protocol`); no wait after a failed read (`not in a spin`); a
  repeated usage pressed or released twice (`repeated in one report`); POSTFail and
  ErrorUndefined taken as keys (`POSTFail and ErrorUndefined`, review P13BS-19); no
  clear of a halted endpoint (`halted endpoint is cleared`); an endpoint over 64 bytes
  taken by `find_keyboard` or `start` (`more than 64 bytes`).

Review fixes (`plan/reviews/2026-12-12-p13b-usb-rpi.md`), each `[killed]` (linux-gcc):
- `hub.hpp`: no port disable after a failed enumeration (`usb_test`, `review P13BU-1`);
  overlapping requests not refused (`review P13BU-13`); C_PORT_CONNECTION never
  acknowledged (`a hub powers its ports`);
- `cdc_ecm.hpp`: the notification buffer aligned to 8 (`review P13BU-2`); no clear of a
  stalled bulk IN (`review P13BU-4`), of a stalled bulk OUT (`halted bulk OUT`), of the
  notification endpoint (`halted notification`); the IN and OUT toggles not reset
  (`dwc2_test`, `halted bulk IN`, `halted bulk OUT`); `discarding_ = false` inside an
  over-long frame, no `discard_limit`, discarded transfers not counted (`usb_test`,
  `review P13BU-5`);
- `enumerate.hpp`: no wait for the connect (`usb_test` and `dwc2_test`, `review
  P13BU-3`); no debounce (`usb_test`, `review P13BU-3`); the bMaxPacketSize0 consistency
  check removed (`disagree on bMaxPacketSize0`).
- P13BU-12, `cdc_ecm.hpp`: no deadline on a send (`usb_test` `review P13BU-12`;
  `dwc2_test` `review P13BU-12 sends`); a send whose deadlines were not armed accepted
  (`deadline cannot be armed`).
- P13BU-11: `cdc_ecm.hpp`: a restart with another MAC taken (`comes back different`); a
  short outage not reported (`bounced_` never set: `repeated flaps`); `detach` leaving
  sends or the receive running, a detached receive answering `closed`, a torn-down
  receive answering `canceled` (`detach cancels`); a restart while a transfer of the
  last one runs (`dwc2_test`, `teardown waits`); `recovery.hpp`: no teardown before the
  restart (`unplugged mid-transfer`), `gone()` ignored (`lost its address`), the root
  port's enable ignored (`nothing in flight`); `hub_path.hpp`: the port status ignored
  (`nothing in flight`), the hub's lease not taken back (`behind a hub`).
- P13B-C1 (linux-gcc, 2026-12-13): `io::pause_until` back in `cdc_ecm.hpp`'s
  notification read and in `recovery.hpp`'s pause (`usb_test`, `P13B-C1 with the timer
  heap full`), in `hid_keyboard.hpp`'s read (`usb_hid_test`, `timer heap full`);
  `hub_path.hpp`'s untimed port status taken as a loss (`usb_test`, `port status that
  could not be timed`).

## Benchmarks

`usb_bench`: the transfer queue's round trip, `find_ecm` on usb-net's configuration,
`parse_notification`. Numbers to be recorded on a quiet machine (the development
machine's load was above 35 when the library landed).

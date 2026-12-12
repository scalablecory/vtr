# usb

Status: experimental (0.1.0). Decision 0070.

The portable half of a USB host: what a class driver and a host controller driver share,
with no controller in it (DWC2 is `hal/dwc2`). It is the core the Raspberry Pi
compositions use to bring up a CDC-ECM network function, directly on a root port or
behind a hub; it is not a device-side (gadget) stack.

- Chapter 9 setup packets, request builders and descriptor parsers (device,
  configuration walk, interface, endpoint, strings, the MAC address string).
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
- `include/vtr/usb/testing/sim_host.hpp`: hosted test doubles: a host controller over
  simulated functions, a standard function, a CDC-ECM function model and a hub model,
  with faults.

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
fails with `no_buffer_space` (it does not run without a buffer).

## Limits and frames

- Control requests time out after `request_limit` (5 s); a deadline that cannot be armed
  (timer heap full) fails the request with `no_buffer_space` rather than waiting
  unbounded. The ECM notification poll counts a pause it could not time in
  `timer_failures`.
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
- Hub: up to `hub_max_ports` (15) ports; `start` waits twice the hub's power-on time
  plus 100 ms; a port reset is polled `hub_reset_polls` (10) times, 10 ms apart, then
  fails with `io_failure`; it needs a scratch lease of 64 bytes or more.
- Coroutine frames: one per awaited request (`control`, `enumerate`, `read_*`, `start`)
  and one for `run`; `receive` is a hand-written awaiter (no frame), `try_transmit` is
  synchronous.

## Known hazards

- One bulk IN in flight per `receive()`: a function that sends faster than the host
  receives is throttled by USB flow control (NAKs), not dropped, but throughput is one
  transfer at a time.
- The ECM link state comes from the function's notifications. A function that never
  sends one (QEMU's usb-net reports connected once) is taken as up from `start`.
- The hub's status-change endpoint is not read: a function plugged in or removed after
  the ports were reset is not noticed (a removed one shows as `not_connected` failures).
- No re-enumeration after a loss (review P13BU-11, open): nothing here resets the root
  port or a hub port again after a disconnect or a port disable; the ECM device's
  transfers then fail with `not_connected` for good (its receive at the caller's
  back-off). A composition that wants the network back re-runs its bring-up.
- No transmit deadline (review P13BU-12, open): a bulk OUT the function NAKs forever (the
  controller retries NAKs) holds the OUT pipe; the slots fill and every later send is
  `tx_full`. Nothing times the OUT pipe out.
- The CLEAR_FEATURE(ENDPOINT_HALT) of a stalled receive has no time limit of its own;
  the receive's token cancels it.

## Not supported

Hot-plug on the root port or behind a hub, hubs behind hubs in the compositions (the
class driver allows it; nothing tests it), split transactions (a high-speed hub with a
full- or low-speed function is refused with `unsupported`: on a Pi 3B, whose LAN9514 hub
is high speed, only a high-speed function behind it works), low-speed functions behind a
hub, isochronous
transfers, suspend and remote wake-up, device mode, RNDIS, NCM, multiple
configurations in use at once, string languages other than the first offered.

## Verification

`usb_test` (linux-gcc, linux-clang, linux-asan), the `usb_descriptor_fuzz` target with
its seed corpus, the shared packet contract for `ecm_device`, `dwc2_test` over the DWC2
register model, and on QEMU raspi3b the Pi compositions (`platforms/rpi-3b` through
usb-hub, `platforms/rpi-zero-2w`).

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

## Benchmarks

`usb_bench`: the transfer queue's round trip, `find_ecm` on usb-net's configuration,
`parse_notification`. Numbers to be recorded on a quiet machine (the development
machine's load was above 35 when the library landed).

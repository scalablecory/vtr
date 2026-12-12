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
  status and port reset, so a function behind a hub enumerates like one on a root port.
- `usb::hid::keyboard`: a keyboard in the HID boot protocol (8-byte reports turned into
  press and release events with US-layout characters, a bounded event ring).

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
  `parse_port_status`, port requests and `hub_device` (power, port status, port reset).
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
slots (default 16) and borrows its notification buffer from itself.

## Limits and frames

- Control requests time out after `request_limit` (5 s); a deadline that cannot be armed
  (timer heap full) fails the request with `no_buffer_space` rather than waiting
  unbounded. The ECM notification poll counts a pause it could not time in
  `timer_failures`.
- Enumeration waits 50 ms in reset, 10 ms of recovery and 2 ms after SET_ADDRESS (USB
  2.0 7.1.7.3, 9.2.6.3); it needs a scratch lease of at least `scratch_bytes` (64).
- IN transfers ask for whole packets (`in_request_size`); a control IN needs room for its
  length rounded up to packets (`control_in_room`): a controller may write a whole last
  packet. `read_string` needs `control_in_room(ep0, 255)`; ECM's `start` takes a scratch
  lease of 256 bytes or more.
- ECM: frames up to the function's wMaxSegmentSize (clamped to 1514); a receive lease
  needs `receive_room()` (the segment rounded to packets plus one packet, 1600 with
  64-byte packets). Frames of 1 to 13 bytes, empty transfers and over-long frames are
  dropped and counted; the receive goes on with the next transfer.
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

## Not supported

Hot-plug behind a hub, hubs behind hubs in the compositions (the class driver allows
it; nothing tests it), split transactions (a high-speed hub with a full- or low-speed
function is refused with `unsupported`), low-speed functions behind a hub, isochronous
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
  report protocol (`boot protocol`); no wait after a failed read (`not in a spin`).

## Benchmarks

`usb_bench`: the transfer queue's round trip, `find_ecm` on usb-net's configuration,
`parse_notification`. Numbers to be recorded on a quiet machine (the development
machine's load was above 35 when the library landed).

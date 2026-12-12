# Changelog: usb

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- `usb::hid::keyboard`: a keyboard in the HID boot protocol (SET_PROTOCOL, SET_IDLE,
  8-byte reports into press and release events with US-layout characters, the phantom
  state and short reports dropped and counted, a bounded event ring).

- First version (phase 13b, decision 0070): USB 2.0 chapter 9 setup packets and
  descriptor parsers; the `transfer` request, `transfer_queue` and the `host_controller`
  and `root_hub` concepts with an awaiter adapter; root-port reset, enumeration,
  configuration and string reads with per-request deadlines; the CDC-ECM class driver as
  an `io::packet_device` (bring-up, packet filter, link notifications, zero-length packet
  framing both ways); a simulated host and functions for tests.

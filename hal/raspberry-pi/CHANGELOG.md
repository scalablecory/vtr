# Changelog: raspberry-pi

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `board`, `card_slot` and `usb_port`: a Raspberry Pi 3's card slot and USB port, each
  started by one call (decision 0246), with a simulated Pi for a program's own tests.
- `network_socket` (`vtr/raspberry_pi/network_socket.hpp`): a 3B's network chip, or a USB
  adapter with CDC-ECM, as a packet device beside keyboards and sticks on one hub. It
  starts its chip by itself, and again after a failure. `usb::sockets` runs it: a program
  that awaits its `run()` as well panics.
- Known hazards: "A second board", "An object that ends too early".

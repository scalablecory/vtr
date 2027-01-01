# Changelog: raspberry-pi

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `network_socket::has_room(frames)`, its driver's: whether the next sends find a place.
Usage guide unchanged: the network asks, and a program does not.
- `card_slot::busy_period` is `sdhci::host`'s, 1 ms as before.
Usage guide unchanged: a program sees no difference.
- `board`, `card_slot` and `usb_port`: a Raspberry Pi 3's card slot and USB port, each
  started by one call (decision 0246), with a simulated Pi for a program's own tests.
- `network_socket` (`vtr/raspberry_pi/network_socket.hpp`): a 3B's network chip, or a USB
  adapter with CDC-ECM, as a packet device beside keyboards and sticks on one hub. It
  starts its chip by itself, and again after a failure. `usb::sockets` runs it: a program
  that awaits its `run()` as well panics.
- `serial_port` (`vtr/raspberry_pi/serial_port.hpp`): whole lines from the header's serial
  port, texts to it by `write()`, and a device that is asked by `ask()` (decision 0273).
  In the simulated Pi `serial_sends()`, `serial_heard` and `on_serial_line`.
- `computer` (`vtr/raspberry_pi/computer.hpp`): the whole Pi as one object with its
  interrupts, timers and loop, and the firmware's heat and power supply to await (decision
  0273). To destroy it while the firmware owes it an answer panics.
- `screen` and `text_screen`: a picture, or a page of text, at the HDMI socket.
- `watchdog` (`vtr/raspberry_pi/watchdog.hpp`): the Pi starts again when its program hangs.
  In the simulated Pi it counts the world's time.
- The parcel counter asks for a scan again only when something of it was lost, or when two
  reads failed with no key between them (decision 0277).
- Known hazards: "A second board", "An object that ends too early", "On a 3B a slow scanner
  can lose a digit while the program paints".

# Changelog: lan95xx

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- First version (phase 13b, decision 0081): the SMSC/Microchip LAN95xx USB Ethernet
  controllers (the Pi 3B's LAN9514) as an `io::packet_device` over any
  `usb::host_controller`: register access by vendor requests, Lite Reset and PHY reset
  with bounded polls, the MAC address given or from the EEPROM, one frame per bulk IN
  transfer, TX command words and a pad byte for whole-packet transfers, the internal
  PHY's link interrupts through the interrupt endpoint; a function model for tests.
- Review 2026-12-12 (P13BS-5, 7, 10, 11, 12, 18): a transfer of whole packets ends with
  a zero-length packet instead of a pad byte (decision 0081 revised; the model now
  refuses bytes past the frame); halted endpoints are cleared; `stop()`, `idle()`,
  `disconnected()` and a restartable `start()`; endpoint sizes checked; the model can
  leave out its RX zero-length packet, and the over-long transfer test checks the discard.

# Changelog: raspberry-pi

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `board`, `card_slot` and `usb_port`: a Raspberry Pi 3's card slot and USB port, each
  started by one call (decision 0246), with a simulated Pi for a program's own tests.
- Known hazards: "A second board", "An object that ends too early".

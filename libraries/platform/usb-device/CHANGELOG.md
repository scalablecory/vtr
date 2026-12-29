# Changelog: usb-device

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `device`, over the `device_controller` concept: the requests of USB 2.0's chapter 9
  (decision 0280). `serial`: text to a computer, which sees a serial port. Known hazards:
  "The number of a vendor belongs to somebody", "A computer may take text with no program
  at its port", "A program that never sets DTR may wait for its text after one that did",
  "A packet may come twice when its acknowledgement was lost", "A lost acknowledgement may
  cost the computer a request", "A computer gives up a device that does not answer in
  time".
- `typing`: what somebody types at the port, a line or a key, over `serial` (decision
  0280, items 12 to 15). `serial` tells a listener what happens at the port. New
  dependency on `async-io`. Known hazards: "The device's own words as commands", "Two
  programs in one line".
- A usage guide with two examples.

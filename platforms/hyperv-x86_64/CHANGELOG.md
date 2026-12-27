# Changelog: hyperv-x86_64

Versions follow [decision
0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## Unreleased

- Each image carries its function-name table, so a panic names its frames (decision 0107
  item 10, `x86_64-uefi`'s `frame_names.cpp`).
- An adapter replaced by another no longer resets the machine: both images go on with the
  new hardware address and a lease of its own. Only a channel that the host keeps still
  ends in the wait and the reset.

- `hello_web_hyperv`: hello-web as one image for Hyper-V and KVM, which finds out at boot
  which it is on (decision 0208), and starts its clock from the host's time (decision
  0209).

## 0.1.0

- First version: the M1 web application as an image for a Generation 2 virtual machine on
  Hyper-V, over NetVSC and StorVSC, or over virtio-net where no adapter is offered
  (decision 0207). Known hazards: "A lasting fault makes a loop of resets", "An adapter
  replaced by another costs the IPv4 connections", "The network device is chosen once",
  "A console that nobody empties loses text".

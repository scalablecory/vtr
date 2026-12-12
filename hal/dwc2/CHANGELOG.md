# Changelog: dwc2

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- First version (phase 13b, decision 0070): the Synopsys DWC2 OTG controller as a USB
  host in buffer DMA mode, a `usb::host_controller` and `usb::root_hub`: core reset and
  host bring-up with bounded waits, the root port, control, bulk and interrupt transfers
  on the host channels with toggles tracked from packet counts, per-stage DMA mapping
  with a bounce buffer for unaligned leases, cancellation by channel halt, port loss and
  shutdown; a register model of the core for tests.

# Changelog: dwc2

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- First version (phase 13b, decision 0070): the Synopsys DWC2 OTG controller as a USB
  host in buffer DMA mode, a `usb::host_controller` and `usb::root_hub`: core reset and
  host bring-up with bounded waits, the root port, control, bulk and interrupt transfers
  on the host channels with toggles tracked from packet counts, per-stage DMA mapping
  with a bounce buffer for unaligned leases, cancellation by channel halt, port loss and
  shutdown; a register model of the core for tests.
- Review fixes (`plan/reviews/2026-12-12-p13b-usb-rpi.md`): a control IN reports at most
  wLength (`control_overruns`); a bulk IN capped at 1023 packets instead of refused; a
  channel's halt after a port loss and at shutdown waited for at most `halt_polls` reads
  (`halt_timeouts`), the channel kept out of use while it reads enabled; the model checks
  LSPDDEV, resets toggles at CLEAR_FEATURE(ENDPOINT_HALT) and can disable the port or
  freeze a channel.

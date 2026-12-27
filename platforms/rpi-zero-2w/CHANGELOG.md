# Changelog: rpi-zero-2w

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Each image carries its function-name table, so a panic names its frames (decision 0107
  item 10, the `aarch64-kernel` platform's).
- README: a `Names: images ...` line (a board platform has no target or include).
- The USB path's loops survive a full timer heap without a spin (finding P13B-C1), and
  the 30 s counter dump goes on after one (P13B-C2); the twin tests both, and a USB loss
  (`m1_sim_rpi_zero_2w_usb_loss`).

## 0.1.0

- First version (phase 13b): the M1 web application on the Zero 2 W board composition,
  over CDC-ECM on the DWC2 OTG port as a host with no hub, on QEMU raspi3b.
- Review fixes (2026-12-12): the USB power domain switched on through the firmware; the
  root port's connect waited for.
- Review P13BU-11 and 12: the USB path supervised (`cdc::ecm_supervisor` over
  `cdc::root_path`), so a lost function is torn down, found again and brought up with
  the link reported down then up; sends time out (`tx_timeouts`); `/stats` reports the
  supervisor's counts.

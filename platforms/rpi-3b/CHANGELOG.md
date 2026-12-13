# Changelog: rpi-3b

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- First version (phase 13b): the M1 web application on the Pi 3B board composition, over
  CDC-ECM behind the USB hub on the DWC2 root port, on QEMU raspi3b.
- Review fixes (2026-12-12): the USB power domain switched on through the firmware; the
  root port's connect waited for; a hub port whose device failed enumeration disabled.
- Review P13BU-11 and 12: the USB path supervised (`cdc::ecm_supervisor` over
  `cdc::hub_path`), so a lost function, hub port or hub is torn down, found again and
  brought up with the link reported down then up; sends time out (`tx_timeouts`);
  `/stats` reports the supervisor's counts.

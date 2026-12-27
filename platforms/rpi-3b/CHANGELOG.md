# Changelog: rpi-3b

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Each image carries its function-name table, so a panic names its frames (decision 0107
  item 10, the `aarch64-kernel` platform's).
- `rpi_3b_sd` and `rpi_3b_sdhost` on a card without the test pattern, such as the one the
  board booted from: its first 1024 blocks are read twice and nothing is written.
- `rpi_3b_sd` runs its card at high speed (`sd::high_speed_card`).
- `rpi_3b_sdhost`: the SD card demo on SDHOST, the chip's other SD controller, with
  `rpi_3b_sdhost_qemu` and a case each in its twin `rpi_3b_sd_sim`.
- README: a `Names: images ...` line (a board platform has no target or include).
- The LAN9514 build (`web_app_rpi_3b_lan`) recovers after a USB loss: the USB supervisor
  over the LAN95xx device, behind `hub_path` with the LAN95xx's function finder
  (`m1_sim_rpi_3b_lan_usb_loss`); its footprint gate requires the supervisor.
- The USB path's loops survive a full timer heap without a spin (finding P13B-C1), and
  the 30 s counter dump goes on after one (P13B-C2); the twins test both.

## 0.1.0

- First version (phase 13b): the M1 web application on the Pi 3B board composition, over
  CDC-ECM behind the USB hub on the DWC2 root port, on QEMU raspi3b.
- Review fixes (2026-12-12): the USB power domain switched on through the firmware; the
  root port's connect waited for; a hub port whose device failed enumeration disabled.
- Review P13BU-11 and 12: the USB path supervised (`cdc::ecm_supervisor` over
  `cdc::hub_path`), so a lost function, hub port or hub is torn down, found again and
  brought up with the link reported down then up; sends time out (`tx_timeouts`);
  `/stats` reports the supervisor's counts.

# Changelog: bcm2835

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- 13b review fixes: `next_pending` decodes the shortcut interrupts (P13B-8); the system
  timer's `arm` reports a compare the counter already passed (`compare::passed`,
  P13B-10); a mailbox call that timed out leaves its buffer to the VideoCore until its
  late answer is taken (`reclaim`, `mailbox_error::abandoned`, P13B-9).
- First version (phase 13b): the BCM2835 interrupt controller and the BCM2836 per-core
  controller, the system timer and its clock, the mini UART, the VideoCore mailbox and
  property channel with the firmware calls, the RNG as a `random::hardware_source`, and
  the PM block's watchdog, reset and power-off. Register-model tests; booted on QEMU
  raspi3b by `platforms/aarch64-kernel`.

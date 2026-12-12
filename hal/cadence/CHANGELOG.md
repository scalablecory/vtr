# Changelog: cadence

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- 13b review fix: `receive(f)`, the receive interrupt's handler, clears the status before
  draining, so a character arriving after the drain is not stranded (P13B-6).
- First version (phase 13b): the Cadence UART, polled, with the baud search; the
  console of `platforms/aarch64-kernel` on QEMU xlnx-zcu102. The receive interrupt
  (`enable_receive_interrupt`, `ack`, `disable_interrupts`).

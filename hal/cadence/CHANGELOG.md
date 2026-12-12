# Changelog: cadence

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- First version (phase 13b): the Cadence UART, polled, with the baud search; the
  console of `platforms/aarch64-kernel` on QEMU xlnx-zcu102. The receive interrupt
  (`enable_receive_interrupt`, `ack`, `disable_interrupts`).

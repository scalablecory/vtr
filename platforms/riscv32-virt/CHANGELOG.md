# Changelog: riscv32-virt

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Device lines through QEMU virt's PLIC (`route_device_lines`, `enable_line`; the
  goldfish RTC's address and source) and the `rv_plic_qemu` demo.

- First version (decision 0041): reset, the linker script (512 KiB of RAM, as on the
  RP2350) and the runtime for QEMU's riscv32 `virt` with no firmware; the constrained
  demo, the overflow and frame-exhaustion failures, a runtime benchmark and a footprint
  gate.

# Changelog: riscv

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- The PLIC (`plic.hpp`): device sources routed to sink lines after the software lines,
  masked from claim until their driver calls `enable_line`; the trap reaches it through
  `set_external_handler`, so an image that does not use it links none of it.

- First version (decision 0041): a direct-mode trap vector on its own stack, a 64-bit
  `mtime` clock, a one-shot `mtimecmp` idle deadline, interrupt lines through the machine
  software interrupt, a locked PMP guard below the main stack, exception reports, the
  NS16550 console and semihosting exit. Boots the constrained demo on QEMU riscv32 `virt`
  with the RP2350 Hazard3 ISA.

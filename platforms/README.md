# platforms

Composition roots for bootable targets: firmware handoff, startup code, linker scripts,
memory map, CPU and interrupt setup, and the selection of drivers for one machine. This is
the only place allowed to depend on everything else; nothing depends on it.

Directories are created when work starts. Phase numbers refer to [PLAN.md](../PLAN.md).
Everything up to phase 12 runs on QEMU; real machines come after and never block earlier work.

| Platform | Runs on | Phase |
|---|---|---|
| [`x86_64-uefi`](x86_64-uefi/README.md): M1 target, x86-64 UEFI | QEMU | 3, 6 |
| [`aarch64-uefi`](aarch64-uefi/README.md): AArch64 UEFI, QEMU `virt` (the M1 app runs) | QEMU | 8 |
| [`aarch64-kernel`](aarch64-kernel/README.md): AArch64 arm64 Image (the Pi's `kernel8.img`), QEMU `raspi3b`, `raspi4b`, `virt`, `xlnx-zcu102` (decision 0050, proposed) | QEMU 11 | 13b |
| [`rpi-3b`](rpi-3b/README.md): the Pi 3B board composition on QEMU `raspi3b`, the M1 app over DWC2, a USB hub and CDC-ECM (decision 0070) | QEMU 11 | 13b |
| [`rpi-zero-2w`](rpi-zero-2w/README.md): the Zero 2 W board composition on QEMU `raspi3b`, the M1 app over DWC2 and CDC-ECM, no hub (decision 0070) | QEMU 11 | 13b |
| `uefi-common`: the runtime the UEFI and kernel-image platforms link (not a component) | | 8 |
| [`mps2-an505`](mps2-an505/README.md): the constrained profile, Cortex-M33 on QEMU `mps2-an505`, no heap or network (decision 0038) | QEMU | 8 |
| [`riscv32-virt`](riscv32-virt/README.md): the constrained profile on RV32, the RP2350 Hazard3 cores' ISA on QEMU riscv32 `virt` (decision 0041, proposed) | QEMU | ad hoc |
| `hyperv`, `aws`, `azure` | External hosts | 13 |
| `x86-uefi` on bare metal | Hardware | 14 |
| `rp2350`: Cortex-M33 and Hazard3 RISC-V cores | Hardware | 14 |
| `rpi-zero2w`, `rpi3b`, `rpi4b`, `rpi5` | Hardware | 14 |
| `esp32` | Hardware | 14 |

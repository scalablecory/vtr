# platforms

Composition roots for bootable targets: firmware handoff, startup code, linker scripts,
memory map, CPU and interrupt setup, and the selection of drivers for one machine. This is
the only place allowed to depend on everything else; nothing depends on it.

A directory is created when work on a platform starts; platforms still to come (cloud
hosts, bare-metal x86-64, the physical boards) are planned in [PLAN.md](../PLAN.md).
Everything before physical hardware runs on QEMU or against register models; real
machines come last and never block earlier work.

| Platform | Runs on |
|---|---|
| [`x86_64-uefi`](x86_64-uefi/README.md): the M1 target, x86-64 UEFI | QEMU `q35` |
| [`aarch64-uefi`](aarch64-uefi/README.md): AArch64 UEFI, QEMU `virt` (the M1 app runs) | QEMU |
| [`aarch64-kernel`](aarch64-kernel/README.md): AArch64 arm64 Image (the Pi's `kernel8.img`), QEMU `raspi3b`, `raspi4b`, `virt`, `xlnx-zcu102` (decision 0050) | QEMU 11 |
| [`rpi-3b`](rpi-3b/README.md): the Pi 3B board composition on QEMU `raspi3b`, the M1 app over DWC2, a USB hub and CDC-ECM (decision 0070) | QEMU 11 |
| [`rpi-zero-2w`](rpi-zero-2w/README.md): the Zero 2 W board composition on QEMU `raspi3b`, the M1 app over DWC2 and CDC-ECM, no hub (decision 0070) | QEMU 11 |
| [`hyperv-x86_64`](hyperv-x86_64/README.md): the M1 app for a Generation 2 VM on Hyper-V, over NetVSC, or virtio-net on QEMU (decision 0207) | Hyper-V; QEMU `q35` with `hv-*` |
| `uefi-common`: the runtime the UEFI and kernel-image platforms link (not a component) | |
| [`web-host`](web-host/README.md): `web::run` for an application file: the Linux, UEFI and simulated hosts `vtr_app` builds on (not a component) | Linux; QEMU `q35`, `virt` |
| [`mps2-an505`](mps2-an505/README.md): the constrained profile, Cortex-M33 on QEMU `mps2-an505`, no heap or network (decision 0038) | QEMU |
| [`riscv32-virt`](riscv32-virt/README.md): the constrained profile on RV32, the RP2350 Hazard3 cores' ISA on QEMU riscv32 `virt` (decision 0041) | QEMU |
| [`rp2350-gpsdo-hat`](rp2350-gpsdo-hat/README.md): the GPSDO HAT's RP2350 firmware, templated over a board: the chip, its register models, the simulated twin | register models on QEMU `mps2-an505`; the chip |

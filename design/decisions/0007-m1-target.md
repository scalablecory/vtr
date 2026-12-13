# 0007: M1 architecture, machine and boot method

- Status: accepted
- Date: 2026-12-06
- Phase: 0
- Governs: `hal/virtio/`, `platforms/x86_64-uefi/`, `tools/image-builder/`,
  `tools/test-runner/`

## Decision
x86-64, QEMU `q35` with KVM, UEFI boot through OVMF from a FAT ESP image
(`EFI/BOOT/BOOTX64.EFI`), one CPU, VirtIO 1.x network device over PCI
(`virtio-net-pci,disable-legacy=on`), serial console on COM1, test exit through
`isa-debug-exit` at port 0xf4. AArch64 `virt` follows in phase 8.

## Consequences
- Firmware provides long mode, an identity map and the memory map; the platform then sets
  up its own GDT, IDT and page tables after `ExitBootServices`.
- The image is a UEFI application, which also boots on real UEFI x86-64 machines (phase 15).
- KVM is required for reasonable test times; TCG works but is slower.

## Evidence
Boot of a hand-built EFI application under KVM took about 3.5 s, mostly OVMF (2026-12-06).

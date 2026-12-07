# drivers

Device and paravirtual drivers. A driver depends on explicit CPU, DMA, bus and interrupt
interfaces, never on the application framework or a specific platform, so it can be tested
against simulated devices and used outside a bootable image.

Each driver is separately selectable and follows the same per-library layout as `libraries/`.
Directories are created when work starts. Phase numbers refer to [PLAN.md](../PLAN.md).

| Driver | Scope | Phase |
|---|---|---|
| `virtio` | Transports, feature negotiation, net, later blk | 6, 12 |
| `nvme` | Controller, queues, namespaces (QEMU's emulated device first) | 12 |
| `vmbus` | Hyper-V VMBus, NetVSC, StorVSC | 13 |
| `ena`, `mana` | AWS and Azure accelerated NICs | 13 |
| `ethernet` | Physical NICs, including GENET and RP1 | 14 |
| `usb` | Host controllers and device classes, including LAN9514 | 14 |
| `sd`, `flash` | SD/eMMC and raw flash | 14 |

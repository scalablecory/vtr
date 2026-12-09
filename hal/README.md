# hal

The hardware abstraction layer ([decision 0025](../design/decisions/0025-compile-time-hal.md)):
every hardware-, hypervisor- or host-OS-specific implementation lives here, behind the
concepts the portable libraries define (streams, datagrams, packet devices, clocks,
entropy, memory providers, PCI configuration access, the virtio transport, the executor's
interrupt and idle sources, and the machine services in `libraries/platform/machine`).
Selection is static: a composition names the backend types it uses, so an unselected
backend adds nothing.

Outside `hal/`, `platforms/` and `examples/`, no non-test source may include an OS or
hardware header or use inline assembly; `tools/check-deps` enforces it. Components here
have kind `hosted` (an operating system API), `driver` (a device, through explicit bus,
DMA and interrupt interfaces) or `machine` (CPU and firmware code), and those kinds live
only here.

| Backend | Components | Kind |
|---|---|---|
| `linux/` | `uring` (io_uring sockets, TAP), `random-linux` (getrandom), `allocators-hosted` (mmap), `topology-linux` (sysfs) | hosted |
| `virtio/` | the virtio driver: PCI transport, feature negotiation, net | driver |

Planned (phase numbers refer to [PLAN.md](../PLAN.md)):

| Backend | Scope | Phase |
|---|---|---|
| `x86_64/`, `uefi/` | CPU, paging, APIC, interrupt entry, TSC; UEFI boot (from `platforms/x86_64-uefi`) | 7 |
| `virtio/` | later blk | 12 |
| `nvme` | Controller, queues, namespaces (QEMU's emulated device first) | 12 |
| `vmbus` | Hyper-V VMBus, NetVSC, StorVSC | 13 |
| `ena`, `mana` | AWS and Azure accelerated NICs | 13 |
| `aarch64/`, `rpi/`, `rp2350/`, `esp32/`, `hyperv/` | Second architecture and boards | 8, 14 |
| `ethernet` | Physical NICs, including GENET and RP1 | 14 |
| `usb` | Host controllers and device classes, including LAN9514 | 14 |
| `sd`, `flash` | SD/eMMC and raw flash | 14 |

A component is `hal/<backend>/<name>/` when a backend has several (`hal/linux/uring/`), or
`hal/<name>/` when the backend is one component (`hal/virtio/`); either way it follows the
per-library layout of `libraries/`.

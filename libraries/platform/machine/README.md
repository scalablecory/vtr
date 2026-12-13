# machine

Status: experimental (0.1.0).

`vtr/machine/machine.hpp` declares the machine-service concepts a HAL backend implements
([decision 0025](../../../design/decisions/0025-compile-time-hal.md)). `dma_domain` is one
device's view of memory ([decision 0039](../../../design/decisions/0039-typed-addresses-and-dma-domains.md)):
typed `dma_addr`s for leases and driver-owned memory, mappings that carry a direction and
can fail, and a `coherent` trait. `linear_dma_domain<Memory>` is the portable domain: one
`phys_addr` to `dma_addr` window over a platform's `dma_memory` policy, with the cache
maintenance a non-coherent policy asks for. The others are `mmio_mapper` (uncached
mappings of a `phys_addr`), `interrupt_lines` (MSI messages per line and the registration
of the sink they are delivered to) and `console`. Concepts only: a backend is a type the
composition names, so selection is static and an unselected backend adds nothing.

Untrusted input: none (concepts only)
Footprint gate: `machine_footprint`

## Every HAL concept

A new backend (`hal/<backend>/`) implements what its compositions use from this list:

| Concept | Library | Implemented by |
|---|---|---|
| `io::byte_stream`, `io::stream_listener`, `io::datagram_socket` | `async-io` | `uring` (Linux), `netstack` (native), `simulation` |
| `io::packet_device` | `async-io` | `uring` TAP, `virtio` net, `simulation` |
| `io::event_source`, `exec::interrupt_source`, idle sources | `async-io`, `executor` | `uring` ring, the UEFI platform's idle source |
| `time::clock` | `time` | Linux monotonic clock, the UEFI platform's TSC clock, the simulator |
| `random::entropy_source` | `random` | `random-linux` (getrandom), RDSEED/RDRAND, the simulator's seed |
| `alloc::memory_provider` | `allocators` | `allocators-hosted` (mmap), the UEFI platform's regions |
| `pci::config_access` | `pci` | the UEFI platform's port access |
| `virtio::transport` | `virtio` | `virtio::pci_transport`, the test device |
| `machine::dma_domain`, `mmio_mapper`, `interrupt_lines`, `console` | `machine` | the UEFI platforms (`identity_dma`, AArch64's `noncoherent_dma`), virtio's `host_dma`, test doubles |
| `serial_bus::spi_controller`, `i2c_controller`, `delay` | `serial-bus` | `serial_bus::sim` (tests); the RP2350's controllers to come |

## Ownership, cancellation, allocation

Concepts, one plain struct (`msi_message`) and `linear_dma_domain`, which holds its
window (24 bytes) and no mappings: map and unmap allocate nothing and cannot exhaust.

## Limits and frames

One window per `linear_dma_domain`. No frames.

## Known hazards

- A `dma_domain` whose `coherent` is false compiles against any driver that does not
  check the trait; drivers whose shared rings assume coherence `static_assert` it
  (`virtio` does).
- `linear_dma_domain`'s window is one range: a device behind several `dma-ranges`
  entries needs a domain with more.

## Not supported

- IOMMU domains (the concept allows them, with `dma_error::exhausted`; no backend
  implements one).
- Level-triggered or legacy INTx interrupts.

## Benchmarks

2026-12-08, Intel Core i7-4810MQ, clang 20 optimized, pinned to CPU 2, median of 5 runs
(`machine_bench`): summing 64 MSI messages through a generic constrained by
`interrupt_lines` and through direct calls both take 0.40 ns per iteration. The compiler
folds both loops to the same constant, so the concept adds no indirection.

## Verification

`tests/machine_test.cpp`: test doubles satisfy each concept and near misses do not
(a domain without `map_static`, one that returns an untyped address, an MMIO mapper
taking an integer, a mapper that is not callable); a generic user drives lines and a
console through the concepts only. `linear_dma_domain`: a lease's mapping covers its
data and tailroom; translation through a window; a range the window cuts is
unaddressable, not truncated; a coherent domain does no maintenance; a non-coherent one
cleans for `to_device`, invalidates in map and unmap for `from_device`, both for `both`,
and nothing when it refuses. AArch64's maintenance runs on QEMU (`a64_dma_qemu`).

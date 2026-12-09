# machine

Status: experimental (0.1.0).

`vtr/machine/machine.hpp`: the machine-service concepts a HAL backend implements
([decision 0025](../../../design/decisions/0025-compile-time-hal.md)): `dma_mapper`
(device addresses for leases and driver-owned memory, with a `coherent` trait),
`mmio_mapper` (uncached mappings), `interrupt_lines` (MSI messages per line and the
registration of the sink they are delivered to) and
`console`. Concepts only: a backend is a type the composition names, so selection is
static and an unselected backend adds nothing.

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
| `machine::dma_mapper`, `mmio_mapper`, `interrupt_lines`, `console` | `machine` | the UEFI platform, test doubles |

## Ownership, cancellation, allocation

Nothing: concepts and one plain struct (`msi_message`).

## Limits and frames

None. No code, no frames.

## Known hazards

None known. A `dma_mapper` whose `coherent` is false compiles against any driver that
does not check the trait; drivers that assume coherence `static_assert` it (`virtio` does).

## Not supported

- IOMMU mappings with per-device address spaces (the mapper interface allows them; no
  backend implements one).
- Level-triggered or legacy INTx interrupts.

## Benchmarks

2026-12-08, Intel Core i7-4810MQ, clang 20 optimized, pinned to CPU 2, median of 5 runs
(`machine_bench`): summing 64 MSI messages through a generic constrained by
`interrupt_lines` and through direct calls both take 0.40 ns per iteration. The compiler
folds both loops to the same constant, so the concept adds no indirection.

## Verification

`tests/machine_test.cpp`: test doubles satisfy each concept and near misses do not
(a mapper without `address_of` or without the coherence trait, a mapper that is not
callable); a generic user drives lines and a console through the concepts only.

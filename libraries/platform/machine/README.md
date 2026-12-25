# machine

Status: experimental (0.1.0).

Names: target `vtr::machine`, include `<vtr/machine/...>`, namespace `vtr::machine`.

What a board offers to drivers, as concepts, and the parts of it that are the same on
every board: a console's serial line, and DMA through one window. For those who write a
driver or a HAL backend. Portable, header-only and without allocation. It names no
hardware and selects nothing at run time: a backend is a type that the composition names
([decision 0025](../../../design/decisions/0025-compile-time-hal.md)).
[USAGE.md](USAGE.md) shows it in use.

- One device's view of memory: typed addresses for buffers and for memory that the driver
  keeps, a direction for each mapping, mappings that can fail, a `coherent` trait
  ([decision 0039](../../../design/decisions/0039-typed-addresses-and-dma-domains.md)).
- A portable domain over a platform's memory, with the cache maintenance that a
  non-coherent one asks for.
- A check for buffers that share a cache line with other data.
- A serial line that a far end which stops reading cannot stop.
- Concepts for mapping registers, for interrupt lines and for consoles.

API: `vtr/machine/machine.hpp`, `vtr/machine/dma_lines.hpp`,
`vtr/machine/serial_line.hpp`.

- `dma_domain`: `map`, `unmap`, `map_static`, `unmap_static`, `coherent`; `dma_direction`,
  `dma_error` and its text (`describe`), `dma_range(lease)`, and
  `dma_read_direction(lease)`, the direction for a read into a lease, which may hold bytes
  already.
- `linear_dma_domain<Memory>`: one `phys_addr` to `dma_addr` window over a `dma_memory`
  policy (`phys_of`, `coherent`, `clean`, `invalidate`).
- `owns_dma_lines<Domain>(lease, offset, bytes)`: whether a device may write there without
  sharing a cache line with bytes outside the lease.
- `mmio_mapper` (uncached mappings of a `phys_addr`), `interrupt_lines` (an `msi_message`
  for each line, and the sink they are delivered to), `console`.
- `serial_line<Port>`: `begin`, `put`, `not_told`, `try_again`. A text waits for room at
  most `stall_ticks()` in all (100 ms in the HALs), and a 64th of that more for each
  character sent; then text is dropped and counted, at one look at the port for each text,
  until the port takes some again.

Examples: `examples/machine_console.cpp` (a console whose reader goes away),
`examples/machine_dma.cpp` (a disk driver on a model of a board with a cache).

Untrusted input: none (concepts, and a serial port's status).
Footprint gate: `machine_footprint`.

## Files

- `include/vtr/machine/machine.hpp`: the concepts, `linear_dma_domain`.
- `include/vtr/machine/dma_lines.hpp`: `owns_dma_lines`.
- `include/vtr/machine/serial_line.hpp`: `serial_line`.
- `include/vtr/machine/testing/host_dma.hpp`: `testing::host_dma`, a domain over the
  host's memory for the tests of drivers, which finds a mapping that is not given back as
  it was taken; `host_dma_ref`, a copyable reference to one.

### HAL concepts

A new backend (`hal/<backend>/`) implements what its compositions use from this list. A
concept for one kind of part (a flash chip, an Ethernet PHY) is in its library:

| Concept | Library | Implemented by |
|---|---|---|
| `io::byte_stream`, `io::stream_listener`, `io::datagram_socket` | `async-io` | `uring`, `iocp`, `netstack` (native), `simulation`; datagrams also `rio` |
| `io::packet_device` | `async-io` | `uring` TAP, `virtio` net, `hyperv` netvsc, `e1000`, `cadence`, `lan95xx`, `simulation` |
| `io::event_source`, `exec::interrupt_source`, idle sources | `async-io`, `executor` | `uring`, `iocp`; the idle sources of `x86_64`, `aarch64`, `cortex_m`, `riscv`, `hyperv` |
| `time::clock` | `time` | `uring`, `iocp`, `x86_64`, `aarch64`, `cortex_m`, `riscv`, `hyperv`, `simulation` |
| `random::entropy_source` | `random` | `random-linux`, `random-windows`, `x86_64`, `aarch64`; `seeded_source` (tests) |
| `alloc::memory_provider` | `allocators` | `allocators-hosted`, `allocators-windows`; the library's own over a span or its pages |
| `pci::config_access` | `pci` | `x86_64` (ports), `pci::ecam_access`, `pci::testing::sim_config` |
| `virtio::transport` | `virtio` | `virtio::pci_transport`, the test device |
| `machine::dma_domain`, `mmio_mapper` | `machine` | `x86_64`, `aarch64`; a domain also `rp1` |
| `machine::interrupt_lines`, `console` | `machine` | `x86_64`, `aarch64`, `cortex_m`, `riscv`; a console also `uefi` |
| `serial_bus::spi_controller`, `i2c_controller`, `delay` | `serial-bus` | `rp2350` (the controllers), `serial_bus::sim` (tests) |
| `io::block_device` | `async-io` | `uring`, `ioring`, `virtio` blk, `hyperv` storvsc, `nvme` |
| `i2c::controller`, `spi::controller`, `i2s::controller` | `i2c`, `spi`, `i2s` | `designware`, `bcm2835`, `rp1`; SPI also `sifive` |
| `pwm::controller`, `adc::controller`; the pin concepts of `gpio` | `pwm`, `adc`, `gpio` | `rp1`; `bcm2835` but for the ADC |
| `usb::host_controller`; `sdio::host_controller` | `usb`, `sdio` | `dwc2`, `xhci`; `sdhci` |
| `alloc::paging_provider` | `allocators` | `allocators-hosted` |

## Ownership, cancellation, allocation

Concepts, one plain struct (`msi_message`) and `linear_dma_domain`, which holds its
window (24 bytes) and no mappings: map and unmap allocate nothing and cannot exhaust. A
`serial_line` holds its port and 24 bytes, allocates nothing, and belongs to one context
at a time: the HAL serializes its cores.

## Limits and frames

One window per `linear_dma_domain`. `owns_dma_lines` knows cache lines of 64 bytes
(`dma_line_bytes`), those of every CPU here. No frames.

## Known hazards

- A `dma_domain` whose `coherent` is false compiles against any driver that does not
  check the trait; drivers whose shared rings assume coherence `static_assert` it
  (`virtio` does).
- **A device's write into a cache line that the CPU also writes can be lost.** Over a
  domain that is not coherent, a destination whose first or last line also holds bytes of
  someone else can come back with the CPU's old data. `map` does not refuse it: the driver
  asks `owns_dma_lines` first.
- **Ask `owns_dma_lines` for all that `map` covers.** `map` and `unmap` maintain the whole
  room of the lease (`dma_range`); a check of the bytes that the device writes alone
  passes a buffer whose end shares a line. A platform's `invalidate` that writes dirty
  lines back as it drops them (AArch64's here) keeps the neighbour's bytes.
- **`map` and `unmap` are no barriers** between memory and a device's registers: the
  driver uses `vtr::barrier`, on coherent boards too.
- **A `serial_line` needs a fine clock.** A character earns `stall_ticks() / 64` ticks: on
  a clock of 1 ms with a bound of 100 ms that is one tick, and a long text is dropped in
  part on a port at 9,600 baud that works; below 64 ticks it is none.
- `linear_dma_domain`'s window is one range: a device behind several `dma-ranges`
  entries needs a domain with more.
- A `serial_line` whose far end takes a little now and then holds the core for each text:
  a text of 4,096 characters for up to 6.5 s with a bound of 100 ms. A UART slower than
  6,400 baud (at that bound) counts as stalled and loses text.

## Not supported

- IOMMU domains (the concept allows them, with `dma_error::exhausted`; no backend
  implements one).
- Level-triggered or legacy INTx interrupts.

## Verification

- `tests/machine_test.cpp`: test doubles satisfy each concept and near misses do not; a
  generic user drives lines and a console. `linear_dma_domain`: what a mapping covers,
  translation, a range that the window cuts, the maintenance for each direction and none
  when it refuses. `owns_dma_lines` at the last byte inside and the first outside a lease.
- `tests/machine_serial_line_test.cpp`: 8 cases on a modelled UART at 9,600 baud, stalled,
  and taking a little now and then; the count of what was lost; a panic's second wait.
- `tests/machine_host_dma_test.cpp`: 4 cases on `testing::host_dma`: what it calls a
  mismatch, what a device may reach, its faults, and a copy in the buffer's place.
- On images: AArch64's maintenance (`a64_dma_qemu`), and a console whose reader stops
  (`console_stall_qemu`, `kernel_console_stall_zcu102_qemu`, `cm_console_stall_qemu`,
  `rv_console_stall_qemu`).
- Mutations: `tests/mutations.json`.

## Benchmarks

2026-12-08, Intel Core i7-4810MQ, clang 20 optimized, pinned to CPU 2, median of 5 runs
(`machine_bench`): summing 64 MSI messages through a generic constrained by
`interrupt_lines` and through direct calls both take 0.40 ns per iteration. The compiler
folds both loops to the same constant, so the concept adds no indirection.

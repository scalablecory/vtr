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
- A driver's transfers: who has a buffer from the moment the device is told of it until the
  device is done or stopped, on each way that the driver can leave
  ([decision 0250](../../../design/decisions/0250-what-machine-this-is-in-the-words-of-the-question.md)).
- A check for buffers that share a cache line with other data.
- A serial line that a far end which stops reading cannot stop, and a console on it.
- Concepts for mapping registers, for interrupt lines and for consoles, and a check that
  says in a sentence what a new board still lacks.
- For tests: memory behind a cache, and a domain that holds its mappings.

API: `vtr/machine/machine.hpp`; the other headers are used one by one (Files).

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
- `console_on<Port>`: `write`, `last_words`, with "[44 characters lost]" when the port takes
  text again.
- `transfers<Domain, Order, N>`: `device_writes(buffer)` and `device_reads(buffer)` give a
  `transfer`, or a `dma_error`; `device_stopped()`, `held_back()`. A `transfer`:
  `give(start)`, then `received(count)` or `finished()`. `Order` is a `device_order`:
  `before_device()`, `after_device()`; `vtr::barrier::dma_order` on a board.
- `board_check<Board, has_dma, has_console, has_mmio>`: true, or it does not compile.
- `testing::cached_memory<Size>`: `bytes`, `seen_by_device`, `order`, `out_of_order`,
  `reset`.

Examples: `examples/machine_console.cpp` (a console whose reader goes away),
`examples/machine_dma.cpp` (a disk driver on a model of a board with a cache, and a disk
that does not answer), `examples/machine_board.cpp` (what a new board supplies).

Untrusted input: none (concepts, and a serial port's status).
Footprint gate: `machine_footprint`.

## Files

- `include/vtr/machine/machine.hpp`: the concepts, `linear_dma_domain`.
- `include/vtr/machine/dma_lines.hpp`: `owns_dma_lines`.
- `include/vtr/machine/serial_line.hpp`: `serial_line`.
- `include/vtr/machine/console_on.hpp`: `console_on`.
- `include/vtr/machine/transfers.hpp`: `transfers`, `device_order`.
- `include/vtr/machine/board_check.hpp`: `board_check` and its parts.
- `include/vtr/machine/testing/cached_memory.hpp`: `testing::cached_memory`, a board's
  memory behind a cache, which counts the barriers that are missing.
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

`transfers` owns the buffers that it takes, `N` at most, and allocates nothing. From `give`
on a buffer is with the device. A return, an exception or a cancelled coroutine that ends
the `transfer` then leaves it there, counted by `held_back()`. It goes back to its pool when
the driver says that the device is done or stopped, and not otherwise: if `transfers` ends
first, the buffer's memory is lost. Its mapping ends with it. For one context at a time.

## Limits and frames

One window per `linear_dma_domain`. `owns_dma_lines` knows cache lines of 64 bytes
(`dma_line_bytes`), those of every CPU here. `transfers` looks through its `N` places for a
free one, and refuses when there is none (`exhausted`): transfers that were given up keep
theirs until the device is stopped. No frames.

## Known hazards

- **`transfers` believes the driver.** `received`, `finished` or `device_stopped()` while
  the device still writes gives away memory that it writes into, and no library can see
  that. Say `device_stopped()` after a reset that the device's manual calls complete.
- **A pool that ends after a driver which did not stop its device** misses a buffer, and
  panics. A driver's destructor stops the device first.
- **A borrowed buffer has no owner to keep it from**: `lease::borrow` over memory that ends
  before the device is stopped leaves the device writing there.
- A `dma_domain` whose `coherent` is false compiles against any driver that does not
  check the trait; drivers whose shared rings assume coherence `static_assert` it
  (`virtio` does).
- **A device's write into a cache line that the CPU also writes can be lost.** Over a
  domain that is not coherent, a destination whose first or last line also holds bytes of
  someone else can come back with the CPU's old data. `transfers` refuses it. `map` does
  not: a driver that maps by itself asks `owns_dma_lines` first.
- **Ask `owns_dma_lines` for all that `map` covers.** `map` and `unmap` maintain the whole
  room of the lease (`dma_range`); a check of the bytes that the device writes alone
  passes a buffer whose end shares a line. A platform's `invalidate` that writes dirty
  lines back as it drops them (AArch64's here) keeps the neighbour's bytes.
- **`map` and `unmap` are no barriers** between memory and a device's registers: a driver
  that maps by itself uses `vtr::barrier`, on coherent boards too. `transfers` has the
  barriers, if the `Order` that it is given is the board's.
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
- One transfer over several buffers. Rings of descriptors: `map_static`, and the driver's
  own record of what is in flight, as the drivers in `hal/` have it.

## Verification

- `tests/machine_test.cpp`: test doubles satisfy each concept and near misses do not; a
  generic user drives lines and a console. `linear_dma_domain`: what a mapping covers,
  translation, a range that the window cuts, the maintenance for each direction and none
  when it refuses. `owns_dma_lines` at the last byte inside and the first outside a lease.
- `tests/machine_serial_line_test.cpp`: 8 cases on a modelled UART at 9,600 baud, stalled,
  and taking a little now and then; the count of what was lost; a panic's second wait.
- `tests/machine_host_dma_test.cpp`: 4 cases on `testing::host_dma`: what it calls a
  mismatch, what a device may reach, its faults, and a copy in the buffer's place.
- `tests/machine_transfers_test.cpp`: 15 cases: a doorbell that throws, a cancelled
  coroutine, more give-ups than places, a stop with and without somebody waiting, a driver
  that ends first; and `cached_memory`, with and without its barriers.
- `tests/machine_console_on_test.cpp` (4 cases), `machine_board_refused_*` (each missing
  part, by its sentence).
- On images: AArch64's maintenance (`a64_dma_qemu`), and a console whose reader stops
  (`console_stall_qemu`, `kernel_console_stall_zcu102_qemu`, `cm_console_stall_qemu`,
  `rv_console_stall_qemu`).
- Mutations: `tests/mutations.json`.

## Benchmarks

2026-12-08, Intel Core i7-4810MQ, clang 20 optimized, pinned to CPU 2, median of 5 runs
(`machine_bench`): summing 64 MSI messages through a generic constrained by
`interrupt_lines` and through direct calls both take 0.40 ns per iteration. The compiler
folds both loops to the same constant, so the concept adds no indirection.

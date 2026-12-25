# Changelog: machine

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `vtr/machine/transfers.hpp` (decision 0250): `transfers`, a driver's buffers that are with
  its device. Nothing but the driver's word that the device is done or stopped gives one
  back: not a return, an exception or a cancelled coroutine. It has the barriers, and
  refuses a buffer that shares a cache line. New hazards: "`transfers` believes the
  driver", "a pool that ends after a driver which did not stop its device" and "a borrowed
  buffer has no owner to keep it from".
- `dma_error::shares_a_line`, which `transfers` gives. A `switch` over `dma_error` without
  a `default` needs the case; there was none outside this library.
- `console_on`, a console on a `serial_line`. `board_check`, what a new board still lacks.
  `testing::cached_memory`, a board's memory behind a cache.
- `vtr/machine/testing/host_dma.hpp`: `testing::host_dma`, a domain for the tests of
  drivers, and `host_dma_ref` for an object that copies its domain. The models of `e1000`,
  `cadence`, `nvme` and `virtio` each had a copy.
  Usage guide unchanged: it shows a board's domain.
- `describe(dma_error)`: why a device cannot have a buffer, in words.
  Usage guide unchanged: the driver in it counts the refusal and shows no text.
- `USAGE.md`, the usage guide, with two examples in the place of the old one, and the
  common sections in the README. Its table of HAL concepts names today's backends, and it
  names three hazards more:
  "Ask `owns_dma_lines` for all that `map` covers",
  "`map` and `unmap` are no barriers" and "A `serial_line` needs a fine clock".
- `dma_lines.hpp`: `owns_dma_lines<Domain>(lease, offset, bytes)` and `dma_line_bytes`, for
  a driver over a domain that is not coherent. New hazard: "A device's write into a cache
  line that the CPU also writes can be lost".
- `dma_read_direction(lease)`: the direction for a device's write into a lease's tailroom,
  `both` when the lease holds bytes that the mapping covers too.
- `serial_line.hpp`: `serial_line<Port>`, a console's text on a UART whose far end may stop
  reading; from `hal/x86_64`, with a bound for each text where it had one for each
  character. New hazard: "A `serial_line` whose far end takes a little now and then holds
  the core for each text".
- Breaking (decision 0039): `dma_mapper` is replaced by `dma_domain`, one device's view
  of memory, whose `map` and `map_static` take a direction and can fail
  (`dma_error::unaddressable`, `exhausted`) and return a typed `dma_addr`; the domain
  owns translation, cache maintenance and how long an address stays valid.
  `linear_dma_domain<Memory>` translates through one window (`dma-ranges`, a DMA mask)
  over a platform's `dma_memory` policy. `mmio_mapper` takes a `phys_addr`, and
  `msi_message::address` is a `dma_addr`.

## 0.1.0 (2026-12-08, phase 7)

- Experimental: the machine-service concepts of decision 0025 (`dma_mapper` with a coherence trait, `mmio_mapper`, `interrupt_lines` with sink registration, `console`) and the list of every HAL concept.

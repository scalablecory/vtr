---
paths:
  - "hal/**"
---

# Drivers and the hardware layer

`hal/` is the only place besides `platforms/` that may name an OS, device, hypervisor or
firmware API or use inline assembly (enforced: `ci.sh deps`). Its backends and devices are
indexed in `hal/README.md`; a new one gets a row there.

## Registers

- Memory-mapped registers are accessed through `vtr::regs` (`libraries/platform/regs`):
  typed registers and fields whose access policy (read-only, write-one-to-clear, ...) is
  checked at compile time. `nvme` and `virtio` predate it and use raw MMIO; a bus device
  (I2C, SPI, USB) has its own register map in the driver.
- Barriers are the bus's policy: `hal/` supplies the instructions a device needs, and
  portable code names none.

## Waits and DMA

- A wait on a device register has a bound, and the path taken when the bound expires is
  tested (`CLAUDE.md`, "Failures are not timeouts").
- Record a hardware assumption (DMA coherency, cache maintenance, ordering) in the
  README rather than block on it: phase 15 runs on hardware.

## Register models

- A device model used by tests is `<dev>_model` in the component's `tests/` (as
  `hal/rp2350/tests/dma_model.hpp`), or in `include/vtr/<name>/testing/` once a second
  component uses it (`tests.md`).
- A model states, in its header comment, which registers and behaviours it models, which
  it does not, and the datasheet sections it follows.

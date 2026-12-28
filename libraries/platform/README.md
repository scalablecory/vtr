# platform

The portable half of hardware support: how firmware and buses describe a machine, the
machine-service and bus concepts that `hal/` backends implement, typed registers, and the
USB host core. Nothing here touches a device: the drivers are in `hal/`, and
[hal/README.md](../../hal/README.md) says which component drives which device.

| Library | What it is for |
|---|---|
| [`machine`](machine/README.md) | The machine-service concepts a backend implements: `dma_domain`, `mmio_mapper`, `interrupt_lines`, `console` |
| [`regs`](regs/README.md) | Typed device registers and fields with access policies checked at compile time, and simulated register buses for tests |
| [`acpi`](acpi/README.md) | Read-only ACPI table discovery |
| [`devicetree`](devicetree/README.md) | A reader of flattened device trees |
| [`pci`](pci/README.md) | PCI and PCIe configuration over a platform's `config_access`; enumeration and resource assignment |
| [`topology`](topology/README.md) | A description of the machine's CPUs, caches and NUMA nodes, from whatever the platform reports |
| [`usb`](usb/README.md) | The USB host core: the `host_controller` concept, enumeration, hubs, recovery and the class drivers (CDC-ECM, HID keyboard) |
| [`usb-device`](usb-device/README.md) | The other end of a USB cable: a board that a computer sees as a serial port |
| [`serial-port`](serial-port/README.md) | Whole lines from a UART: a scale, a GPS receiver, a terminal |
| [`serial-bus`](serial-bus/README.md) | Synchronous SPI and I²C for drivers that run to completion |
| [`spi`](spi/README.md), [`i2c`](i2c/README.md) | Asynchronous, transaction-level SPI and I²C |
| [`gpio`](gpio/README.md), [`pwm`](pwm/README.md), [`i2s`](i2s/README.md) | GPIO pins and edges, PWM channels, I²S and TDM audio streams |
| [`adc`](adc/README.md) | Analogue inputs: one conversion, or a paced capture with lost samples reported |

Each library's README cites the decision records behind it.

Which of `serial-bus` and `spi`/`i2c` a driver uses is in
[hal/README.md](../../hal/README.md#which-spi-and-i2c-abstraction-a-driver-uses).

## How they depend on each other

`regs <- gpio` and `usb <- usb-device`. Every other library here depends only on `core/` and `io/` (`buffer`,
`coro`, `time`, `async-io`), or on nothing: `acpi`, `devicetree`, `regs` and
`serial-bus` stand alone. The bus libraries never depend on `executor` (a checked rule).

## Shared conventions

- **Concepts, not classes.** `machine` and the bus libraries state concepts, each bus
  with a simulated implementation (`sim.hpp`); a backend is a type the composition names,
  so an unselected one adds nothing.
- **Contract suites.** The asynchronous bus libraries ship theirs under
  `include/vtr/<name>/testing/`; a controller driver in `hal/` passes it over its
  register model.
- **What firmware and devices report is untrusted.** ACPI tables, device trees, PCI
  configuration, topology reports and USB descriptors are parsed with bounds and fuzzed
  (`fuzz/` in `acpi`, `devicetree`, `pci`, `topology`, `usb`).

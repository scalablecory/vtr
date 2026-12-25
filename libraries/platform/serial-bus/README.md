# serial-bus

Status: experimental (0.1.0).

Names: target `vtr::serial-bus`, include `<vtr/serial_bus/...>`, namespace `vtr::serial_bus`.

SPI and I2C as device drivers see them, the shape decision 0036 gives buses: a
controller serializes the devices on one bus, and a device binding owns its chip select
or address and its configuration. Drivers are templates over an endpoint concept, so a
board's controller and the simulated controllers of the tests plug in alike, and a bus
that is not selected adds nothing. It is not a controller driver: those live in `hal/`
with their chip (the RP2350's are in `hal/rp2350`). [USAGE.md](USAGE.md) shows it in use.

- `spi_controller` and `i2c_controller`: one transfer or transaction, `std::expected`
  errors (`bus_error`: a NAK of the address or of a byte, a lost or stuck bus, a timeout,
  a controller fault).
- `spi_device<C>` and `i2c_device<C>`: the bindings; `spi_endpoint` and `i2c_endpoint`:
  what a driver takes.
- `device_error`: what a device driver reports, the bus errors first, then wrong
  identity, failed read-back, never ready, empty, bad value, unsupported, out of range,
  out of sequence, started anew.
- `describe(error)`: a `bus_error` or a `device_error` in words, for the person who runs the
  program.
- `delay`: `wait_us(n)`, how a driver waits; every wait on a device is a bounded number
  of these.
- `sim.hpp`: simulated SPI and I2C controllers with byte-level targets (the device
  register models), a simulated clock, and faults injected at a chosen transaction and
  byte.

Untrusted input: none (the bus moves bytes; the drivers that read them validate them).
Footprint gate: `serial-bus_footprint`.

## Files
- `include/vtr/serial_bus/serial_bus.hpp`: the error types, the SPI and I2C controller,
  binding and endpoint concepts and classes, the delay concept.
- `include/vtr/serial_bus/sim.hpp`: the simulated clock, controllers and target
  interfaces, and fault injection.

### SPI and I2C transfers
SPI (`transfer(config, write, read)`): chip select asserted, `write` clocked out (what
arrives meanwhile is dropped), then `read.size()` bytes clocked in while 0x00 goes out,
chip select released. Each call is one chip-select assertion, so a device that wants a
select pulse per command gets one. The configuration carries the chip select, the mode
(CPOL and CPHA) and the device's highest clock; the controller switches between devices
of different modes on one bus (the HAT's AS6500s are mode 1, its DAC8830s mode 0).

I2C (`write_read(address, write, read)`): START, address with write, `write`, then a
repeated START, address with read, `read` (the last byte not acknowledged), STOP. Either
half may be empty. A driver whose device wants a STOP between setting a register address
and reading it (the Si534x, RM Figure 8.5) makes two calls.

## Ownership, cancellation, allocation
Nothing is allocated. A binding holds a pointer to its controller and its configuration;
the controller must outlive it. Transfers are synchronous and complete or fail before
they return; there is nothing to cancel. The simulated controllers hold pointers to their
targets and fixed arrays.

## Limits and frames
`sim::spi_controller<N>`: N chip selects; `sim::i2c_controller<N>`: N targets, found by a
linear search. One injected fault at a time. No coroutines.

## Known hazards
- **Synchronous transfers block.** A controller's `transfer` returns when the bytes have
  moved; on a cooperative single core a long transfer at a slow clock (a 400-write
  Si534x list at 400 kHz, about 30 ms) holds the core. Drivers split their long work into
  steps, and the composition decides where to run them.

## Not supported
- Full-duplex SPI (the bytes that arrive while `write` goes out are dropped).
- 10-bit I2C addresses, SMBus packet error checking, clock stretching limits (the
  controller's own bound), multi-master arbitration beyond reporting its loss.
- Asynchronous (DMA, interrupt-completed) transfers: `i2c` and `spi` have them.

## Verification
- `serial_bus_test`: bindings carry their chip select, mode and address; reads with no
  device are all ones (SPI) or `nak_address` (I2C); a target's NAK ends a transaction;
  injected faults at the address, a written byte, the repeated START, a read byte and the
  STOP; a fault's count and `clear`; each error has a text of its own.
- The mutation specs, each killed by `serial_bus_test`, are in `tests/mutations.json`.
- The device drivers' tests (`hal/ti`, `hal/sciosense`, `hal/skyworks`) run every
  driver against its register model on these controllers.

## Benchmarks
See `serial_bus_bench`: a binding's forwarding cost against a direct controller call.
2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), linux-clang
(clang 20, optimized), under the measurement lock on a quiet machine (1-minute load 0.99
to 1.14, no other work), `tools/bench/collect.py --runs 5 serial_bus_bench`: every case
(an `spi_device` transfer, the controller called directly, an `i2c_device` write_read)
reads 0.1 ns, below what the harness resolves: over a bus that answers at once the
compiler folds the call, so the forwarding costs nothing measurable here.

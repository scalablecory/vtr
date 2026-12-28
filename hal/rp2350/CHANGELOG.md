# Changelog: rp2350

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `adc.hpp`: `adc_block`, the analogue-to-digital converter as `adc`'s controller, with
  the chip's temperature sensor, and its model, `testing/adc_model.hpp`. A new dependency
  on `adc`. Known hazards: an access while clk_adc stands still, and what the datasheet
  leaves open about the converter.
  Usage guide unchanged: `pico2` hands it out as a part, and its guide shows it.
- `usb_device.hpp`: `usb_controller`, the USB controller as a device for `usb-device`, and
  its model at the end of a simulated cable, `testing/usb_device_model.hpp`. A new
  dependency on `usb-device`. Known hazards: what it assumes of flags, aborts and resets,
  and a lost ACK of a control transfer's last packet.
  Usage guide unchanged: it is for who writes a board's part.
- Breaking: `clocks` is made from the chip, `rp::clocks clocks(rp::mapped_chip{})`, and
  finds its six blocks itself; `clocks::buses` is gone. A chip is anything with
  `at(address)`, `testing/clocks_model.hpp` too. The guide's boards are shorter by it.
- `i2s.hpp`: `i2s_transmitter`, sound for an I2S amplifier by PIO and DMA, and
  `i2s_program.hpp`, its program and its clock. `testing/i2s_ear.hpp` hears what the wires
  say. New dependencies on `i2s`, `buffer` and `barrier`. Known hazards: a DMA channel's
  count and place after an abort, one that does not stop, and a sound that is cut off.
  Usage guide unchanged: `pico2` hands it out as a part, and `i2s`'s guide shows it.
- `dma`: `disarm`, `enable_interrupt` and `read_address`; `pio::block`: `clear_fifos` and
  `enable_irq_line`. Their models have the registers, a reset, and pass over the cycles in
  which nothing happens; the DMA's reads a test's own memory (`address_of`).
  Usage guide unchanged: they are for a driver over both blocks.
- `pwm_slice`, a counter of the PWM block as `pwm`'s controller with two outputs, and
  `watchdog`, with a register model of each in `testing/`, and one of the ticks. A new
  dependency on `pwm`. Known hazards: a PWM output that goes on after a panic, and what a
  stopped slice takes over.
  Usage guide unchanged: it is about PIO programs and tasks, and `pico2` hands both out.
- `earlier_program.hpp`: `end_earlier_program`, for a start-up after a debugger's restart
  or a watchdog's. It gives pins the levels of the new program, and lets clocks run that
  were switched off.
  Usage guide unchanged: a start-up calls it, no program does.
- Breaking: `clocks::buses` has the ring oscillator's registers too (`base::rosc`). Fixed:
  `clocks::start` moved the chip onto that oscillator without asking whether it runs,
  which stopped the chip for good after a program that had switched it off. It starts it
  first, or answers with the new `clock_error::rosc_not_stable`. It also ends a rescue of
  clk_sys (8.1.5), after clk_sys runs again, and undoes a divider of clk_peri. The guide's
  boards pass the new registers.
- `testing/clocks_model.hpp`: the ring oscillator can be stopped, a clock whose source
  stops is rescued or stands still (`sys_stopped`), and `faults()` counts all of it.
- `testing/models.hpp`: the pins' model has a reset of its blocks, after which a pad keeps
  what it was given last, as on the chip.
- `testing/i2c_model.hpp`: a device on the bus can be a chip's own model
  (`serial_bus::sim::i2c_target`), such as `ti`'s TMP117.
  Usage guide unchanged: it is for a board's simulation, and `pico2` has that.
- For tasks (decision 0243): `gpio_bank`, pins that are taken once and waited for;
  `timer_clock`, a timer as the program's clock and as a delay; `clock_hz` and
  `chip_selects` of the two masters, which `i2c::immediate` and `spi::immediate` ask. The
  guide has a program with two tasks, the examples `rp2350_house` and
  `rp2350_house_pico2`. A new dependency on `gpio`, `time` and `async-io`.
- The bodies of `spi.hpp` are in `detail/spi_impl.hpp`.
- Breaking: `spi_master::transfer` and `i2c_master::write_read` are `[[nodiscard]]`.
- `describe` for `pio_error`, `pio::asm_error`, `dma_error`, `clock_error` and `pll_fault`:
  each error in words, for the person who runs the program.
- The register models are public, for a program's own tests: the headers of
  `vtr/rp2350/testing/`, in namespace `vtr::rp2350::testing`.
- Breaking: `spi_master::open` returns whether it opened, `[[nodiscard]]`. It is false, and
  touches nothing, while a DMA exchange runs; it disabled the SSP under it before.
  Usage guide unchanged: it names the SPI header, and opens no master.
- [USAGE.md](USAGE.md), a guide, with the examples `rp2350_tank`, `rp2350_tank_pico2`
  and `rp2350_gate`.
- Fixed: `i2c_master` checks and frees the lines after an abort that finished, as its
  contract said, and not only after one that did not. A device that still held SDA then
  made the next transaction fail with `arbitration`.

## 0.1.1

- The DW_apb_i2c register map, `i2c_timing_for` and the `i2c_lines` concept come from
  `hal/designware` (decision 0098; the same names in `rp2350::`); `vtr::rp2350` depends on
  `designware`. The SCL-count test moved to `designware_i2c_test`.

## 0.1.0

- First version (GPSDO HAT ad-hoc plan, item F2): clocks and PLLs with limits checked at
  compile time and a glitch-free switch of XIN between the TCXO and the OCXO; the 64-bit
  timer with carry-safe reads and alarms; GPIO, pads and SIO with the isolation latch
  opened last; a constexpr PIO encoder, a PIO block driver and the edge capture, PPS
  divider and PPS placer programs; the SPI master (GPIO chip selects, at most eight
  frames in flight; a `serial_bus::spi_controller`) and slave. Each tested against a register model written from the
  datasheet; nothing has run on the chip.
- Known hazards: XIN changes while the ROSC runs the chip; RP2350-E9 (pull-down inputs);
  the edge capture's count wraps every 2^33 cycles; a full RX FIFO drops an edge capture.
- A timed-out SPI transfer stops the SSP and resets the block before releasing the chip
  select, so no queued frame goes out later unselected (`spi_master` now takes the
  RESETS bus and the block's reset bit).
- The I2C master (DW_apb_i2c): `serial_bus::i2c_controller` with NAK, arbitration and
  bounded-timeout reporting, an abort or block reset when the bus stops, and the
  12.2.13 bus clear by hand on the pins.
- The UARTs: `hal/arm`'s PL011 port on clk_peri (a new dependency on `arm`), the pins,
  and the HAT's receiver UART switch with its power rules.
- DMA: paced and chained channels with completion, bus-error reporting and a bounded
  abort (RP2350-E5's workaround); `fifo_ring` for the PIO edge captures; SPI exchanges
  by DMA (`spi_master::start_exchange`).

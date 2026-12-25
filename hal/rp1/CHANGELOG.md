# Changelog

## Unreleased

- `describe(error)`: each error in words, for the person who runs the program.
- Breaking: the blocks' `start()` is `[[nodiscard]]`. The ADC's, and through designware the
  I²C and SPI blocks', is `in_use`, touching nothing, while an operation is queued or
  running.
- Fixed: a second `adc_block::start()` drained the FIFO and started the converter again
  under a running read or capture. After a refused restart the ADC and the PWM block still
  counted as started.
  Usage guide unchanged: it starts none of these blocks, and names them only.
- [USAGE.md](USAGE.md), a guide, with the examples `rp1_quiz`, `rp1_quiz_pi5` and `rp1_lost`
  in place of `rp1_example`.
- Fixed: a task in `wait_edge` or `wait_level` slept on when the chip was lost. The poll
  that finds no chip now ends every such wait with `gpio::error::fault`; an armed pin
  stays armed.
- A pin's `wait_edge` returns `gpio::edge_awaiter`; `gpio_bank` has none of its own.
  Usage guide unchanged: a wait for an edge looks and ends as before.
- `gpio_bank::present()` asks whether the chip answers, and a pin's `level()` is `read()`
  with `fault` for a lost link, both with nothing armed too.
- Fixed: a PWM apply canceled after its registers were written completed with its waveform,
  and then the old one came back; one canceled on its way through the inactive level
  completed `canceled` after the output had gone there. From the first write an apply now
  completes with its waveform, which stays. Known hazard: "A canceled PWM apply can still
  take effect".
- Fixed: a pin given back during a level wait can be waited for by its next owner before the
  next `poll()`; the ADC's `next_due()` is due at once after a queued capture's cancel, and
  the PWM's after the cancel of an apply that waits behind another.
- Fixed: on a pin armed for both kinds, an edge between STATUS's read and IRQRESET was
  lost. The driver reads STATUS once more and delivers it. The read costs one PCIe round
  trip an edge, on such pins only. Hazard: a pulse between STATUS's read and IRQRESET is
  lost.
- A bank-0 pin with edges is a `gpio::level_input`: `level_awaiter` is the gpio library's,
  and the bank keeps one list of level waiters instead of a pointer a pin.
- `spi_block::start` refuses a `native_selects` above the instance's count
  (`invalid_argument`), which it capped before.

## 0.5.0

The DMA controller (decision 0095's ordering): `dma_block` (the DMA block on designware's
DW_axi_dmac), `sram_domain` (a DMA domain over BAR2's mapping at RP1's SRAM system address),
the DREQ table (`dreq`, `spi_dreq`, `i2s_dreq`; unverified, from Linux's bindings) and
`ssi_dma_for`; `spi_block` takes a DMA path, so a native select carries any length.
`rp1_model::device_access` for RP1's own bus masters, the model's SRAM aligned as a mapped
BAR, and `rp1_dma_test`.

## 0.4.0

The PWM blocks and the clock outputs, experimental (decision 0088): `pwm_block` (PWM0 and
PWM1 as the PWM controller at clk_pwm, trailing-edge channels changed at an overflow, a
stop and a polarity change through the inactive level, bounded waits, the RELOAD
interrupt or polled) and `pwm_pin_function`; `clock_output` (GPCLK0 to GPCLK5, the pad
output enabled only on a running generator, a parent PLL's LOCK checked), `gpclk_divider`
and `gpclk_pin_function`; the PWM register model, `rp1_pwm_test`, GPCLK's cases in
`rp1_test`, and CLOCKS_MAIN's model counting pad-output glitches. The ADC (decision
0099): `adc_block` (one conversion or a DIV-paced capture from the FIFO, lost samples
reported, the temperature sensor as input 4) and `adc_temperature_millicelsius`; the ADC
register model, `rp1_adc_test` and `rp1_adc_fuzz`. The I²S blocks (decision 0088):
`i2s_block` attaches I2S0 to I2S2 to `hal/designware`'s DW_apb_i2s controller with clk_i2s
as its bit clock (refused while unknown, read again at each open), routed and acknowledged
through the endpoint; `i2s_pin_function` (Table 4: I2S0 on a2, I2S1 on a4, GPIO 18 to 27);
`rp1_i2s_test` over designware's model. `vtr::rp1` now depends on `pwm`, `adc`, `i2s` and
`buffer`.

## 0.3.0

The I²C and SPI blocks, experimental (decisions 0088 and 0098): `i2c_block` and
`spi_block` attach a claimed block to `hal/designware`'s controllers at clk_sys, routed and
acknowledged through the endpoint; `i2c_gpio_lines` (the bus clear through bank 0's
overrides), `spi_gpio_selects` and 3.6.1's chip-select counts, the slave-only SPI4 and SPI7
refused; `rp1_i2c_test` and `rp1_spi_test` over designware's models; the GPIO model's
`on_pin` hook. `vtr::rp1` now depends on `designware`, `i2c`, `spi` and `time`.

## 0.2.0

GPIO bank 0, experimental (decisions 0088 and 0097): `claim_gpio` and `gpio_bank` (pins
claimed once, RIO outputs and toggles through the atomic aliases, inputs, Table 4's
function select per pin, the pads, the overrides, VOLTAGE_SELECT), edge and level
interrupts through IO_BANK0's MSI-X vector with IACK or polled; the GPIO register model,
`rp1_gpio_test`, `rp1_gpio_fuzz` and `rp1_gpio_asm_check`. `vtr::rp1` now depends on `gpio`
and `async-io`.

## 0.1.0

First release, experimental (decision 0097): the RP1 endpoint layer (identification, BAR
mapping, block claims with their aliases, clocks and sources, MSI-X routing with IACK,
polled fallback, whole-chip reset recovery), the PLL lock stepper and the generator
functions, and the simulated RP1 (`vtr/rp1/testing/`).

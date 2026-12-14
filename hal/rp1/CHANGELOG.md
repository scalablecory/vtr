# Changelog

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

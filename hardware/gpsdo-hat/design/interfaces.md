# Nets between sheets

The contract between the schematic's sheets: every net that crosses a sheet, its
driver, and where it goes. A sheet's own internal nets are its business; these names
are fixed, so the sheets can be drawn separately. Nets ending `_H` are on the HAT side
of the Pi translators. The hardware profile (`design/hardware/gpsdo-hat.md`) explains
each block.

## Supplies (all from `power` unless noted)
| Net | Source | Users |
|---|---|---|
| GND | everywhere | everywhere |
| +5V_PI | `pi` (header pins 2, 4) | `power` (mux input 1) |
| +3V3_PI | `pi` (header pins 1, 17) | `pi` (translators' Pi side, ID EEPROM, PI3V3_ADC divider) |
| VBUS | `power` (USB-C) | `power` (mux input 2) |
| +5V_SYS | `power` (TPS2121 output) | `power` regulators, `synth` (PPS drivers at 5 V) |
| +3V3 | `power` TLV75733P, always on | `mcu`, `pi` (HAT side), logic everywhere, TMP117s, `gnss` (V_BCKP via diode) |
| +3V3_GNSS | `power` TLV75733P, enabled by GNSS_PWR_EN | `gnss` (LC99T VCC, antenna supply) |
| +3V3_CLK | `power` TPS7A9401 (1 A; the loads sum to about 410 mA, 780 mA at datasheet maxima) | `ocxo` (buffer, fan-out), `measure` (TDCs, TCXO, edge pickers, XIN mux), `synth` (Si5340 VDDA and VDDO, gates, retime flip-flop, 10 MHz drivers) |
| +1V8_SYN | `power` TPS7A9401 from +3V3_CLK | `synth` (Si5340 VDD) |
| +6V_BOOST | `power` TPS61089, enabled by OCXO_PWR_EN; LC-filtered to the local `+6V_FILT` | `power` (TPS7A4701, TPS7A4901) |
| +5V_OCXO | `power` TPS7A47 | `ocxo` (OCXO Vcc only) |
| +5V_REF | `power` TPS7A4901 from +6V_BOOST (the TPS7A2050's 6.0 V input limit is below the boost's 6.14 V maximum) | `ocxo` (REF7040, DACs, op-amps) |

## Control and status (MCU GPIOs; `mcu` assigns the pins)
Every RP2350 GPIO comes out of reset with its internal pull-down on (36 to 113 kohm), so
a pull-up on an MCU-driven net is 10 kohm or less. All 48 GPIOs are used (the pin map is
in `notes_mcu.md`): a new MCU signal takes a pin from an existing one.

| Net | Direction | Other end |
|---|---|---|
| OCXO_PWR_EN | MCU out | `power`: boost and both LDO enables (pull-down: off at reset) |
| GNSS_PWR_EN | MCU out | `power`: GNSS LDO enable (pull-up: on at reset) |
| PWR_SRC_ST | MCU in | `power`: TPS2121 ST (which input is selected) |
| USB_CC1_ADC, USB_CC2_ADC | MCU ADC | `power`: CC lines through 10 kohm |
| V5_SYS_ADC | MCU ADC | `power`: +5V_SYS through a 2:1 divider |
| PI3V3_ADC | MCU ADC | `pi`: +3V3_PI through a 2:1 divider |
| ANT_ISENSE_HI, ANT_ISENSE_LO | MCU ADC | `gnss`: each end of the 10 ohm antenna shunt through a 10k/10k divider (about 1.65 V; the ADC reads to ADC_AVDD and is not 5 V tolerant). Current = 2 (HI - LO) / 10 ohm; the dividers' offset (up to 3 mA) is calibrated with the antenna off. |
| ANT_EN | MCU out | `gnss`: TPS2553 EN |
| ANT_FAULT_N | MCU in | `gnss`: TPS2553 FAULT (open drain, pulled up to +3V3) |
| GNSS_RESET | MCU out | `gnss`: gate of the RESET_N open-drain NMOS (high resets) |
| GNSS_BOOT | MCU out | `gnss`: 1 kohm to the module's BOOT (driven only to enter download mode) |
| UART_SEL | MCU out | `gnss`: TS5A23157 select (pull-down: Pi to MCU at reset) |
| XIN_SEL | MCU out | `measure`: 74LVC1G157 select (pull-down: TCXO at reset) |
| EXT_SEL | MCU out | `measure`: the two 2:1 multiplexers for the external inputs |
| PICK_ARM | MCU out | `measure`: CLR of every edge picker |
| TDC_RSTIDX | MCU out | `measure`: both AS6500s' RSTIDX |
| TDC1_INT_N, TDC2_INT_N | MCU in | `measure`: AS6500 INTERRUPT |
| SYN_RST_N | MCU out | `synth`: Si5340 RSTb |
| SYN_OE_N | MCU out | `synth`: Si5340 OEb (pull-up: outputs off at reset) |
| SYN_INT_N | MCU in | `synth`: Si5340 INTRb |
| HDR_OCXO10M_EN, HDR_ENS10M_EN | MCU out | `synth`: LMK1C1102 output enables for the header 10 MHz (pull-down: off) |
| LED_STATUS, LED_LOCK | MCU out | `mcu`: LEDs |

## Buses (MCU)
| Net | Users |
|---|---|
| SPI1_SCK, SPI1_MOSI, SPI1_MISO | `measure` (AS6500 x 2), `ocxo` (DAC8830 x 2; no MISO) |
| TDC1_CS_N, TDC2_CS_N, DACC_CS_N, DACF_CS_N | one each |
| I2C_SDA, I2C_SCL | `ocxo` (TMP117 at 0x48 and 0x4A), `measure` (TMP117 at 0x49 by the TCXO), `synth` (Si5340); pull-ups on `mcu` |
| MCU_U0_TX, MCU_U0_RX | `mcu` UART0 to `gnss` (the UART switch's MCU side, to the Pi) |
| MCU_U1_TX, MCU_U1_RX | `mcu` UART1 to `gnss` (the receiver; TX through 1 kohm) |
| PI_SPI_SCK_H, PI_SPI_MOSI_H, PI_SPI_CS_N_H | `pi` to `mcu` (SPI0 slave) |
| PI_SPI_MISO_H | `mcu` to `pi` |
| ATTN_H | `mcu` to `pi` |
| PI_TXD_H | `pi` (the Pi's TX) to `gnss` (switch common 1) |
| PI_RXD_H | `gnss` (switch common 2) to `pi` (the Pi's RX) |
| USB_DP, USB_DM | `power` (connector side, after ESD) to `mcu` (27 ohm series resistors on `mcu`) |
| SWCLK_H, SWDIO_H, RUN_N | `pi` to `mcu` |

## Clocks and timing signals
| Net | Driver | Users |
|---|---|---|
| CLK_OCXO_XIN | `ocxo` fan-out | `measure` (XIN mux input 1) |
| MCU_XIN | `measure` (XIN mux output) | `mcu` XIN |
| TDC1_REFCLK, TDC2_REFCLK | `ocxo` fan-out | `measure` |
| SYN_REFIN | `ocxo` fan-out | `synth` Si5340 IN0 |
| OCXO_10M_DRV | `ocxo` fan-out | `synth` (OCXO 10 MHz SMA driver bank) |
| OCXO_10M_HDR | `ocxo` fan-out | `synth` (LMK1C1102 gate for the header) |
| OCXO_PPS_PIO | MCU (PIO) | `ocxo` (retime flip-flop D) |
| OCXO_PPS | `ocxo` (flip-flop Q, clocked by the OCXO) | `measure` (TDC2 channel 4, via the external-input mux), `pi` (translator) |
| GNSS_PPS | `gnss` (LC99T 1PPS through 33 ohm; TDC1 takes it through a Schmitt buffer on `measure`) | `measure` (TDC1 channel 1), `mcu` (GPIO), `synth` (GNSS PPS SMA driver), `pi` (translator) |
| GNSS_CLK10 | `gnss` (CLK_OUT) | `measure` (edge picker) |
| ENS_10M | `synth` Si5340 OUT0 | `synth` (SMA driver bank, header gate) |
| ENS_10M_RB | `synth` Si5340 OUT2 | `measure` (edge picker, TDC2 channel 2) |
| ENS_PPS_PIO | MCU (PIO) | `synth` (retime flip-flop D) |
| ENS_PPS | `synth` (flip-flop Q, clocked by Si5340 OUT1) | `measure` (TDC1 channel 2), `synth` (SMA driver), `pi` (translator) |
| OCXO_10M_GATED, ENS_10M_GATED | `synth` (LMK1C1102) | `pi` (translator) |
| PI_GPCLK_H | `pi` (translator) | `measure` (edge picker, TDC2 channel 1) |
| MARKER_H | `pi` (translator) | `measure` (TDC2 channel 3, via the external-input mux) |

## Pull resistors: one owner per net
A net's pull resistor is placed once, on the sheet named here; no other sheet adds one.

| Pull | Nets | Sheet |
|---|---|---|
| Down | ANT_EN, UART_SEL, GNSS_RESET | `gnss` |
| Down | PICK_ARM, XIN_SEL, EXT_SEL, TDC_RSTIDX; PI_GPCLK_H, MARKER_H, ENS_10M_RB, GNSS_CLK10, CLK_OCXO_XIN, OCXO_PPS (100k, so inputs never float) | `measure` |
| Up | TDC1_CS_N, TDC2_CS_N (10k to +3V3_CLK) | `measure` |
| Up | ANT_FAULT_N (10k to +3V3) | `gnss` |
| Up | GNSS_PWR_EN (10k), PWR_SRC_ST (10k) | `power` |
| Down | OCXO_PWR_EN (100k) | `power` |
| Up | PI_SPI_CS_N_H, PI_TXD_H (10k to +3V3) | `pi` |
| Up | SYN_OE_N (2.2k: beats the Si5340's internal 20k pull-down and the RP2350's) | `synth` |
| Down | HDR_OCXO10M_EN, HDR_ENS10M_EN: no board resistor; the LMK1C1102's internal 300k on 1G and the RP2350's reset pull-down | `synth` |
| Up | RUN_N (10k), I2C_SDA, I2C_SCL (2.2k) | `mcu` |

Local nets: GNSS_RXD (`gnss`), +6V_FILT (`power`). The module's TXD is the net
MCU_U1_RX itself.

## Firmware rules the hardware imposes
- The Si5340 starts with 1.8 V control levels: write IO_VDD_SEL (0x0943 bit 0) = 1 first.
- While +3V3_GNSS is off, keep UART_SEL low and stop driving MCU_U1_TX: the LC99T
  forbids voltage on its I/O while unpowered.
- Start the OCXO (OCXO_PWR_EN) only after the Pi has booted, and on USB only when the
  CC voltages advertise 1.5 A or more.

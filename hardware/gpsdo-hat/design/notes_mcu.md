# Sheet `mcu`: notes

The RP2350B (QFN-80), its W25Q128JVSIQ flash, the core regulator, BOOTSEL, two LEDs and
the GPIO assignment. Sources are cited at the top of `sheet_mcu.py`: the RP2350 datasheet
release 9 [DS], "Hardware design with RP2350" release 3 [HW] with its Minimal KiCad design
R4, the Pico 2 datasheet [P2], Winbond W25Q128JV rev I [W] and the Abracon
AOTA-B201610S3R3-101-T datasheet rev A [L].

## Pin map
Functions are the FUNCSEL columns of [DS] Table 677 (section 9.4). "SIO" is a plain
GPIO. Every one of the 48 GPIOs is used, so none is left for a test point.

| GPIO | Pin | Net | Function | Why here |
|---|---|---|---|---|
| 0 | 77 | MCU_U0_TX | F2 UART0 TX | UART0's first pair; top edge, towards the receiver |
| 1 | 78 | MCU_U0_RX | F2 UART0 RX | as above |
| 2 | 79 | UART_SEL | SIO out | receiver controls grouped next to its UARTs |
| 3 | 80 | GNSS_BOOT | SIO out | as above |
| 4 | 1 | MCU_U1_TX | F2 UART1 TX | UART1's first pair, next to UART0 (both go to `gnss`) |
| 5 | 2 | MCU_U1_RX | F2 UART1 RX | as above |
| 6 | 3 | GNSS_RESET | SIO out | receiver controls |
| 7 | 4 | ANT_EN | SIO out | receiver controls |
| 8 | 6 | SPI1_MISO | F1 SPI1 RX | SPI1's first group (8-11) |
| 9 | 7 | TDC1_CS_N | SIO out | the group's CSn pin, driven as a GPIO (chip selects are software) |
| 10 | 8 | SPI1_SCK | F1 SPI1 SCK | |
| 11 | 9 | SPI1_MOSI | F1 SPI1 TX | |
| 12 | 11 | TDC2_CS_N | SIO out | chip selects next to the bus |
| 13 | 12 | DACC_CS_N | SIO out | |
| 14 | 13 | DACF_CS_N | SIO out | |
| 15 | 14 | TDC1_INT_N | SIO in | TDC interrupts next to their bus |
| 16 | 16 | TDC2_INT_N | SIO in | |
| 17 | 17 | ANT_FAULT_N | SIO in | slow input |
| 18 | 18 | SYN_INT_N | SIO in | Si5340 lines together (18, 19, 25) |
| 19 | 19 | SYN_RST_N | SIO out | |
| 20 | 20 | GNSS_PPS | PIO in | PIO group 20-24, see below |
| 21 | 21 | OCXO_PPS_PIO | PIO out | |
| 22 | 22 | ENS_PPS_PIO | PIO out | |
| 23 | 23 | PICK_ARM | PIO out | |
| 24 | 25 | TDC_RSTIDX | PIO or SIO out | next to the group, so the same PIO program can pulse it in step with the PPS |
| 25 | 26 | SYN_OE_N | SIO out | |
| 26 | 27 | HDR_OCXO10M_EN | SIO out | header 10 MHz gates together |
| 27 | 28 | HDR_ENS10M_EN | SIO out | |
| 28 | 36 | XIN_SEL | SIO out | clock selects together |
| 29 | 37 | EXT_SEL | SIO out | |
| 30 | 38 | PWR_SRC_ST | SIO in | slow input |
| 31 | 39 | LED_STATUS | SIO out | |
| 32 | 40 | PI_SPI_MOSI_H | F1 SPI0 RX | SPI0 slave group 32-35, bottom-right corner by SWCLK/SWDIO/RUN: all Pi lines in one place |
| 33 | 42 | PI_SPI_CS_N_H | F1 SPI0 CSn | |
| 34 | 43 | PI_SPI_SCK_H | F1 SPI0 SCK | |
| 35 | 44 | PI_SPI_MISO_H | F1 SPI0 TX | |
| 36 | 45 | ATTN_H | SIO out | with the Pi SPI |
| 37 | 46 | LED_LOCK | SIO out | |
| 38 | 47 | I2C_SDA | F3 I2C1 SDA | |
| 39 | 48 | I2C_SCL | F3 I2C1 SCL | |
| 40 | 49 | USB_CC1_ADC | ADC0 | ADC inputs are GPIO 40-47 only |
| 41 | 52 | USB_CC2_ADC | ADC1 | |
| 42 | 53 | V5_SYS_ADC | ADC2 | |
| 43 | 54 | PI3V3_ADC | ADC3 | |
| 44 | 55 | ANT_ISENSE_HI | ADC4 | the shunt's two ends on adjacent channels, sampled back to back |
| 45 | 56 | ANT_ISENSE_LO | ADC5 | |
| 46 | 57 | OCXO_PWR_EN | SIO out | the 42 digital nets need 2 of the ADC pins; static enables there put no edges next to the ADC inputs |
| 47 | 58 | GNSS_PWR_EN | SIO out | as above |

- **PIO group.** GNSS_PPS, OCXO_PPS_PIO, ENS_PPS_PIO and PICK_ARM are GPIO 20-23, with
  TDC_RSTIDX on 24. A PIO block sees 32 GPIOs from GPIOBASE, which can be only 0 or 16
  ([DS] section 11.7, Table 1070), so 20-24 is inside both windows (0-31 and 16-47); any
  PIO block can own the group with either base. Contiguous pins let one program use a
  single IN base for the PPS and consecutive SET/OUT/side-set pins for the outputs.
- **Interfaces.** SPI0 (slave) and SPI1 (master) are on their primary F1 pins, UART0 and
  UART1 on F2 (not the F11 auxiliary UART pins), I2C1 on F3. TDC1_CS_N sits on the SPI1
  CSn pin but is driven as SIO, like the other three chip selects, so a multi-byte
  transaction holds its device selected whatever the PL022's framing does (its CSn
  pulses between frames in Motorola mode with SPH = 0).
- **Clocks.** XIN = MCU_XIN, a 3.3 V CMOS clock from the `measure` mux; XOUT is not
  connected ([DS] 8.2.1, Table 2).

## Circuit
- **Supplies.** IOVDD (8 pins), QSPI_IOVDD, USB_OTP_VDD and VREG_VIN from +3V3. 100 nF
  per supply pin ([HW] 2.2.1), except that QSPI_IOVDD and USB_OTP_VDD (pins 68 and 69,
  adjacent) share one, as C12 does in the Minimal design ([HW] 2.2.1 names exactly this
  pair as its one exception); 10 uF bulk.
- **ADC_AVDD** through 200 ohm into 2.2 uF (as Pico 2, [P2] 5.3) plus 100 nF at the pin.
  The ADC's reference is ADC_AVDD, so its accuracy is the 3.3 V rail's, and about
  150 uA x 200 ohm = 30 mV is lost in the filter.
- **Core regulator** as [DS] Figure 25: CIN 4.7 uF, AOTA-B201610S3R3-101-T 3.3 uH from
  VREG_LX to DVDD, COUT 4.7 uF, a second 4.7 uF on DVDD ([DS] 6.3.8: away from LX/COUT),
  100 nF on each DVDD pin, VREG_FB from COUT, VREG_AVDD through 33 ohm + 4.7 uF.
  The layout must follow [DS] Figure 26 (ground returns, copper cut under LX).
- **Inductor polarity.** Symbol pin 1 = footprint pad 1 = the white polarity dot =
  DVDD (VOUT); pin 2 = VREG_LX. This is the orientation indicator in [DS] Figure 26 and
  L1 in the Minimal design R4 (pad 1 on +1V1, dot beside it). The footprint
  `gpsdo-hat.pretty/L_Abracon_AOTA-B201610S3R3-101-T` is drawn here: KiCad's
  L_Abracon_AOTA-B201610S has no polarity mark. Pads 0.7 x 1.7 mm at +/-0.7 mm, from the
  Minimal design (Abracon's land pattern is 1.0 x 1.6 mm pads with a 1.0 mm gap).
- **Flash.** W25Q128JVSIQ (16 MB, the most one chip select addresses, and the part the
  reference designs use; a smaller W25Q saves cents and would cap the A/B image slots).
  Wired straight to the QSPI pins ([W] 3.3 pin table). No CS pull-up: the Minimal design
  leaves it unfitted for this part ([HW] 3.1).
- **BOOTSEL**: QSPI_SS through 1 kohm to a TS-1088-AR02016 (4 x 3 mm, JLCPCB basic part)
  to ground ([HW] 3.1).
- **USB**: 27 ohm in series at the chip ([HW] 5.1); USB_DP/USB_DM are the connector side.
- **RUN**: 10 kohm to +3V3 and 100 nF to ground (1 ms). The Minimal design relies on the
  internal pull-up and a button; here RUN is a line driven by the Pi's open-drain NMOS
  (`pi`), so the external pull-up and capacitor keep noise off it and stretch power-on
  reset.
- **Test points** (bare pads): SWCLK_H, SWDIO_H, RUN_N (a probe without a Pi) and
  MCU_XIN.
- **I2C**: 2.2 kohm pull-ups on I2C_SDA and I2C_SCL.
- **LEDs**: GPIO high lights them through 470 ohm. Yellow (KT-0603Y, Vf 2.4 V, about
  1.9 mA) for LED_STATUS and yellow-green (KT-0603YG, Vf about 2.1 V, about 2.4 mA) for
  LED_LOCK; a true green (Vf about 3.1 V) leaves no headroom at 3.3 V.
- **TESTEN** does not exist on the RP2350: [DS] Tables 1674-1679 list all 80 pins and
  none is TESTEN (the RP2040 had one). Nothing to tie.

## Symbol and footprint checks
- KiCad's `MCU_RaspberryPi:RP2350B`: all 80 pin numbers and names equal [DS] Tables
  1674-1679; pin 81 is GND, the exposed pad.
- KiCad's `QFN-80-1EP_10x10mm_P0.4mm_EP3.4x3.4mm`: pin 1 at the top of the left side,
  counter-clockwise, 0.4 mm pitch, exposed pad 81 of 3.4 x 3.4 mm, as [DS] Figure 149
  (D2 = E2 = 3.4 mm). Its pads are 0.20 x 0.80 mm centred 4.95 mm out; [DS] Figure 150
  recommends 0.22 x 0.78 mm centred 4.90 mm out. The difference is within IPC practice.
- KiCad's `W25Q128JVS` symbol and `SOIC-8_5.3x5.3mm_P1.27mm` footprint: pins as [W]
  3.3; package code S is 5.28 mm body, 7.90 mm span ([W] 10.1).

## Unverified, and for other sheets
- **ANT_ISENSE_HI/LO exceed the ADC range.** The shunt sits at +3V3_GNSS (3.3 V), but the
  ADC reads 0 to ADC_AVDD (about 3.27 V after the filter), and GPIO 40-47 are not
  fault tolerant (IOVDD + 0.5 V max, [DS] Table 1680). `gnss` should divide both ends
  with matched dividers, or use a current-sense amplifier into one ADC input.
- **+3V3_PI divider.** `interfaces.md` lists `mcu` (sense divider) as a user of
  +3V3_PI, but PI3V3_ADC is "`pi`: +3V3_PI through a 2:1 divider". This sheet draws no
  divider; `pi` must, and the Supplies row should drop `mcu`.
- **Pull resistors against the internal pull-down.** Every GPIO resets to input with
  its pull-down on ([DS] Table 1674), 36 to 113 kohm at 3.3 V ([DS] Table 1683).
  GNSS_PWR_EN's pull-up (`power`) and SYN_OE_N's (`synth`) should be 10 kohm or less
  (2.6 V or more against the strongest pull-down) to hold a clean high through reset.
- **Inductor stock.** JLCPCB lists the AOTA-B201610S3R3-101-T as C42411119 with no stock
  on 2026-12-12; it may need ordering from LCSC or another distributor and consigning.
- **RP2350B stepping.** MPN "RP2350B" (LCSC C42415655, 6436 in stock); the stepping
  delivered (A4 expected, which has the E9 GPIO leakage fix of A3) is checked at order.
- **RUN capacitor and OpenOCD.** 100 nF on RUN slows the release to about 1 ms; check
  that OpenOCD's reset timing from the Pi tolerates it (bench).
- LCSC numbers for passives, LEDs and the switch come from JLCPCB's parts search on
  2026-12-12; their Datasheet fields point at LCSC's datasheet pages.
- All 48 GPIOs are used. A new MCU signal needs a pin freed: for example, EXT_SEL and
  XIN_SEL could share one if both muxes always switch together (not assumed here).

## Nets that are single-pin when the sheet is built alone
Driven or used by other sheets: ANT_EN, ANT_FAULT_N, ANT_ISENSE_HI, ANT_ISENSE_LO,
ATTN_H, DACC_CS_N, DACF_CS_N, ENS_PPS_PIO, EXT_SEL, GNSS_BOOT, GNSS_PPS, GNSS_PWR_EN,
GNSS_RESET, HDR_ENS10M_EN, HDR_OCXO10M_EN, MCU_U0_RX, MCU_U0_TX, MCU_U1_RX, MCU_U1_TX,
OCXO_PPS_PIO, OCXO_PWR_EN, PI3V3_ADC, PICK_ARM, PI_SPI_CS_N_H, PI_SPI_MISO_H,
PI_SPI_MOSI_H, PI_SPI_SCK_H, PWR_SRC_ST, SPI1_MISO, SPI1_MOSI, SPI1_SCK, SYN_INT_N,
SYN_OE_N, SYN_RST_N, TDC1_CS_N, TDC1_INT_N, TDC2_CS_N, TDC2_INT_N, TDC_RSTIDX,
UART_SEL, USB_CC1_ADC, USB_CC2_ADC, USB_DM, USB_DP, V5_SYS_ADC, XIN_SEL (46 nets).
Built alone the sheet also puts PWR_FLAGs on +3V3 and GND; with `power` in the build it
does not, since `power`'s regulator drives +3V3.

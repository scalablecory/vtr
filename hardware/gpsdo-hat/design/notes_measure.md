# Sheet measure: notes

This sheet holds two AS6500 TDCs, the edge pickers, the 12 MHz TCXO with the XIN
multiplexer, the external inputs and the TMP117.
- Code: `sheet_measure.py`.
- Passive part numbers: `bom_gnss_measure.py`.
- Datasheets were read on 2026-12-12. LCSC numbers and stock come from JLCPCB's part search on the same day.

## Sources
| Part | Document | Used for |
|---|---|---|
| AS6500 | ScioSense DS000640 v4-00 (2020-02-28), [link](https://www.sciosense.com/wp-content/uploads/2023/12/AS6500-Datasheet.pdf) | Figures 3 and 4 (pins), Figure 6 (levels), section 9.3 and 9.4, Figure 56 (application), Figure 57 (package) |
| SN74LVC1G74 | TI SCES794G | Pin Functions (DCU), function table |
| 74LVC1G157 | Nexperia data sheet Rev. 12 (2023-08-15) | Table 3 (pins), Table 4 (function) |
| SN74LVC1G17 | TI SCES351Y | Pin Functions (DCK) |
| SiT5356 | SiTime data sheet Rev 1.08 (2023-01-01) | Table 13 (pins), Table 1, ordering code, Layout Guidelines |
| TMP117 | TI SNOSD82D (September 2022) | Table 5-1 (pins), Table 7-1 (address), section 9.1 (layout) |
| BAT54SLT1G | onsemi BAT54SLT1/D Rev. 15 | SOT-23 pinout |
| 4D02 array | UNI-ROYAL chip resistor array specification JLC-01-015 (2017-06-12), from LCSC (C25724) | 3.1 equivalent circuit, 3.2 dimensions (4D02 = convex, 2.0 x 1.0 mm) |

## Channels
| TDC | STOP | Source |
|---|---|---|
| 1 | 1 | GNSS_PPS through an SN74LVC1G17 on +3V3_CLK (see below) |
| 1 | 2 | ENS_PPS |
| 1 | 3 | GNSS_CLK10 through a picker |
| 1 | 4 | TCXO (12 MHz) through a picker |
| 2 | 1 | PI_GPCLK_H through a picker |
| 2 | 2 | ENS_10M_RB through a picker |
| 2 | 3 | mux: MARKER_H (EXT_SEL low) or EXT_PPS (high) |
| 2 | 4 | mux: OCXO_PPS (EXT_SEL low) or the picked external 10 MHz (high) |

Each STOP and REFCLK pin has 10 ohm in series and 100 kohm to ground at the pin, as in
Figure 56. TDC1_REFCLK and TDC2_REFCLK come from the clock sheet.
- The four STOP pull-downs of each TDC are one 4 x 100k array (UNI-ROYAL
  4D02WGJ0104TCE, 0402x4 convex, LCSC C25724) beside the chip: STOP1 to STOP4 are pins
  29, 28, 22 and 21, all on one side of the QFN. The pull-downs are DC parts; the 10 ohm
  series resistors, which carry the timed edges, stay discrete. The array's
  element-to-element capacitance (a fraction of a pF) couples two STOP pins that are
  both driven from a low impedance (10 ohm plus an LVC output): a 3.3 V, 1 ns edge
  through 0.2 pF into about 25 ohm is under 20 mV, a few ps of shift on a 3 V/ns edge,
  and only when two edges coincide within a nanosecond.
- REFCLK keeps a discrete 100k at its pin.

## Calculations and checks
- **AS6500 supply**: a single 3.3 V supply, as in section 9.4.
  - DVDD33 (pins 2, 12, 40) and RVDD33 come from +3V3_CLK. TVDD33 (pins 20, 27) is fed through 10 ohm.
  - VDD18O (the internal regulator's output) feeds DVDD18. CVDD18 and TVDD18 (pins 18, 19, 31) come from it through 10 ohm.
  - Every pin gets 100 nF. Each supply node gets 22 uF.
  - Supply power is about 60 mW per chip, so budget 25 mA at 3.3 V.
- **REFCLK**: 2 to 12.5 MHz is allowed (10.0 MHz maximum in 4x mode). The clock sheet gives 10 MHz.
- **Levels**: the CMOS inputs need VIL <= 0.4 V and VIH >= VDD33 - 0.4 V (Figure 6). 74LVC outputs on +3V3_CLK meet that at the low currents involved (VOH 3.2 V at 100 uA).
- **GNSS_PPS is buffered, not direct.** The LC99T gives VOH >= VCC - 0.4 V, and its VCC is +3V3_GNSS. The STOP input wants VIH >= +3V3_CLK - 0.4 V.
  - The two rails come from different regulators, so the margin is zero, or negative when +3V3_CLK is the higher of the two.
  - An SN74LVC1G17 (Schmitt, VIH about 2.0 V at 3.3 V) on +3V3_CLK restores the level.
  - It adds about 3 to 4 ns of delay with up to about 1 ns of variation across temperature. The variation is the drift of one constant offset, which the calibration absorbs.
  - **This deviates from the profile's "direct".**
- **Edge pickers**: each 74LVC1G74 has D tied high and ~PRE tied high.
  - CLK is the input. ~CLR is PICK_ARM, with a 100 kohm pull-down so every picker is cleared at reset.
  - The first rising edge after PICK_ARM goes high sets Q, which goes to the STOP pin. ~Q is not connected.
  - The fmax of 100 MHz-plus is far above 54 MHz (PI_GPCLK).
  - Metastability is a concern only when the arm edge is within the setup/hold window of a clock edge. That costs one count of the input clock, not a wrong time.
- **SPI**: mode 1 (CPOL 0, CPHA 1). Levels are VIL 0.8 V and VIH 0.7 x VDD33 (2.31 V). The MCU's 3.3 V IO meets them.
  - TDC1_CS_N and TDC2_CS_N have 10 kohm pull-ups. That is at most 10 kohm, so they beat the RP2350's reset pull-down (36 kohm minimum), giving at least 3.3 x 36 / 46 = 2.6 V.
  - Every other pull resistor on an MCU-driven net is a pull-down.
- **RSTIDX and DISABLE**: RSTIDX is shared (TDC_RSTIDX) and has one 100 kohm pull-down (Figure 56 draws one per chip; the earlier design placed both on the one net, a duplicate).
  - DISABLE is per chip and not routed to the MCU. It is tied to ground instead of Figure 56's 100 kohm: the pin acts only when PIN_ENA_DISABLE is set, and then a high level disables the stops (8.4.4), so ground means never disabled. The firmware leaves PIN_ENA_DISABLE clear.
- **INTERRUPT**: the CMOS output is active low. TDC1_INT_N and TDC2_INT_N go to the MCU without a pull-up.
- **Unused pins**: REFOSCI and REFOSCO are left open, because no quartz is used ("Not used: Open"). The TSTO pins (4 to 7, 9) and NC pins (1, 3, 8, 10) are also left open.
- **Clock-input pull-downs**: 100 kohm to ground on PI_GPCLK_H, MARKER_H, ENS_10M_RB, GNSS_CLK10, CLK_OCXO_XIN and OCXO_PPS. Each of these can float while its driver is off or high-impedance, for example with the Pi off, the Si5340 outputs disabled, the LC99T unpowered, or the fan-out output disabled. The load is negligible.
  - The two external-input multiplexers share EXT_SEL and sit together; one 4 x 100k array beside them holds the pull-downs on MARKER_H, EXT_PPS_IN, EXT_SEL and OCXO_PPS (the floating-capable inputs of both). The others stay discrete, each by its picker or the XIN mux.
- **TCXO**: SiT5356AI-FQ-33N0-12.000000Y. Its ordering code gives the LVCMOS output, the ±0.1 ppm grade, 3.3 V, and pin 1 as NC.
  - The NC pins are grounded, following the layout guideline.
  - Decoupling is 0.1 uF plus 10 uF, as Table 13 requires.
  - The output impedance is about 17 ohm. With 33 ohm in series, TCXO_12M sees about 50 ohm and feeds both the picker and the XIN mux.
- **XIN mux**: a 74LVC1G157. Input I0 is TCXO_12M (selected when S is low, which is the reset state). Input I1 is CLK_OCXO_XIN. S is XIN_SEL with a 100 kohm pull-down. The output goes through 33 ohm to MCU_XIN.
- **External inputs** (not populated in v1): a U.FL connector, 100 ohm in series and a BAT54S clamp to GND and +3V3_CLK, all DNP.
  - A populated 100 kohm pull-down holds EXT_PPS_IN (in the multiplexers' array) and EXT_10M_IN low.
  - With the parts fitted, a 5 V CMOS source is limited to (5 - 3.3 - 0.3) / 100 = 14 mA into the clamp.
  - EXT_10M goes through its own picker into mux 2. EXT_SEL has a 100 kohm pull-down, so the reset state selects MARKER_H and OCXO_PPS.
- **TMP117**: ADD0 is tied to V+, giving address 0x49. It runs on +3V3 and connects to I2C_SDA/I2C_SCL. ALERT is not connected.
  - The footprint has no thermal pad, following TI's advice for accuracy.
  - Place it next to the TCXO, on the same copper island if the layout allows.

## Current per rail
| Rail | Load | Typical | Worst |
|---|---|---|---|
| +3V3_CLK | 2 x AS6500 (60 mW each, section 7) | 36 mA | 50 mA |
| +3V3_CLK | SiT5356 (Table 1: 44 mA typ, 53 mA max at 3.3 V, 12 MHz) | 44 mA | 53 mA |
| +3V3_CLK | 5 pickers, 3 muxes, the '1G17 (dynamic: Cpd x V x f, plus the load) | 3 mA | 8 mA |
| +3V3_CLK | pull-ups and pull-downs | < 0.5 mA | 0.7 mA |
| +3V3_CLK | **total** | **about 84 mA** | **about 112 mA** |
| +3V3 | TMP117 (135 uA while converting) | 0.14 mA | 0.2 mA |

## Part choices and alternatives
- **AS6500-FQFM** (LCSC C17394132) has no stock at JLCPCB. Order from a distributor and consign it. There is no drop-in alternative: TDC7200 has less resolution and only 1 STOP channel.
- **SiT5356AI-FQ-33N0-12.000000Y** (C1011952) also has no stock. Alternatives are SiT5356 with another stability grade, such as -FU- for ±0.2 ppm, or a SiT5155.
- **SN74LVC1G74DCUR** (C70285) is chosen. The alternative is a 74LVC1G74GT (Nexperia, XSON8). It has different pins and needs a different footprint.
- **74LVC1G157GW,125** (Nexperia, C135822) is chosen because TI's datasheet would not download. Its pinout matches SN74LVC1G157DCK, so that part could be used instead.
- **U.FL**: Hirose U.FL-R-SMT-1(80) (C88374).

## Unverified, and open
- **AS6500 exposed pad.** The pin table names no pin 41. Figure 57 shows a 4.7 mm exposed pad. It is grounded here, and the footprint is KiCad's QFN-40 with a 4.6 mm pad. Ask ScioSense whether the pad is ground or may be left floating. Grounding it is the usual practice for this die.
- **AS6500 with ceramic 22 uF.** Figure 56 shows tantalum. Whether the internal 1.8 V regulator is stable with low-ESR ceramic was not found in the datasheet. If it is not, swap in a tantalum case A, or add 1 ohm in series.
- The **'1G17 delay on GNSS_PPS**, and the 10 ohm/100 kohm networks, add fixed offsets per channel. The calibration absorbs them.
- **Stock**: AS6500 and SiT5356 have none at JLCPCB.
- The **channel map** follows the brief. GNSS_PPS buffering is the one change, and interfaces.md and the profile need updating to match.

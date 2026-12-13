# Sheet `ocxo`: design notes

The OCXO, its 3.3 V buffer and fan-out, the OCXO PPS retime flip-flop, the control
voltage and two temperature sensors. Source: `sheet_ocxo.py`. The hardware profile
(`design/hardware/gpsdo-hat.md`, "The OCXO and its control voltage") and research note
r5 set the architecture; this note records what the schematic adds or changes, and why.

Datasheets were downloaded on 2026-12-12 and read with `pdftotext -layout`:

| Part | Document | Table used |
|---|---|---|
| SN74LVC1G125 | TI SCES223U (Aug 2026) | Pin Functions (DBV), 5.5 Electrical Characteristics |
| LMK1C1108 | TI SNAS814A (Jan 2022) | Table 5-1, 6.5, 8.3, 10 |
| SN74LVC1G74 | TI SCES794G (Sep 2021) | Pin Functions (DCU) |
| REF7040 | TI SNAS781G (Sep 2023) | Table 6-1 (DGK), 7.9 |
| DAC8830 | TI SLAS449D (Sep 2007) | Terminal Functions (SO-8), Electrical Characteristics, p. 21 |
| OPA2387 | TI SBOS984G (Sep 2023) | Table 5-2 (DGK), 6.x |
| TMP117 | TI SNOSD82D (Sep 2022) | Table 5-1 (DRV), 11.1 (thermal pad) |
| OSC5A2B02 | CTI module specification (copies: VA3TO board doc rev. A, May 2023; DL6GL PDF) | pinout table, bottom view |

LCSC numbers were checked against LCSC's product records (part, maker, package, stock)
on the same day.

## The OCXO and its footprint
- **Pins** (CTI bottom view): 1 Out, 2 GND, 3 Vref = EFC input (0 to 4 V, >= 100 kohm,
  positive slope), 4 NC, 5 Vcc 5 V.
- **No dimensioned drawing exists** in any source found (CTI's sheet, VA3TO's board
  document, DL6GL, time-nuts, PA7ELF). The footprint
  `gpsdo-hat.pretty/OCXO_CTI_OSC5A2B02_THT` takes:
  - the pin order from CTI's bottom view (3-2-1 in one column, 4 and 5 at the corners of
    the other), mirrored to the top view;
  - the pitch of the standard 1 x 1 inch OCXO pattern, as in KiCad's
    `Oscillator_OCXO_Morion_MV317`: a 19.05 mm square, the middle pin at 9.525 mm;
  - pads 2.6 mm with 1.3 mm drills, larger than the usual 1.7/1.0, for the uncertainty.
- **UNVERIFIED: measure the salvaged unit with calipers before layout** (pin pitch, pin
  diameter, the can's outline and standoff). If the pins sit elsewhere, only the
  footprint changes.
- **Output waveform.** CTI's sheet says HCMOS (VOH >= 4.5 V into 15 pF); one hobbyist
  sheet (PE1ONS) measured a sine of 6 Vpp unloaded on one unit. The schematic takes the
  HCMOS case: 100 ohm series into the 5 V-tolerant SN74LVC1G125 at 3.3 V (inputs to
  6.5 V; the resistor limits edge current into the input clamp and damps the stub). A
  DNP option covers the sine case: fit the 100 nF and both 10 kohm (bias at 1.65 V),
  remove the 100 ohm. A 6 Vpp sine would still exceed the input range; then add an
  attenuator. **(bench)**
- **Supply.** +5V_OCXO with 10 uF + 100 nF at the pins. Current: <= 600 mA at start,
  <= 250 mA steady (CTI); 380 to 490 mA heating, 230 mA idle measured by PE1ONS.

## Fan-out
- **LMK1C1108** (8 outputs). Seven are needed: XIN mux, TDC1 and TDC2 REFCLK, Si5340
  IN0, OCXO SMA driver, header gate, and the OCXO PPS retime clock. The eighth (Y7) is
  a spare left open ("Unused outputs can be left floating", SNAS814A 8.3); its test
  point and 15 ohm went to save parts (a DMTD reference later would need them back).
  The LMK1C1106 has six and does not fit.
- **Terminations.** The LMK1C110x output impedance is 50 ohm typical at 3.3 V
  (SNAS814A 6.5), so a large series resistor would overshoot 50 ohm: 15 ohm in series
  on each output (about 65 ohm source; slows the edge, damps the trace). The
  SN74LVC1G125 (about 15 ohm) gets 33 ohm.
- **Enable.** 1G (synchronous output enable, 300 kohm internal pull-down) is tied to
  FAN_VDD, the chip's own supply: always on. Not an MCU net, so the earlier 10 kohm
  pull-up did nothing a direct tie does not.
- **Supply.** A 120 ohm ferrite (BLM18PG121SN1D) from +3V3_CLK, 100 nF per VDD pin
  (three) and 10 uF: SNAS814A section 10 recommends one 0.1 uF per supply pin and,
  optionally, a ferrite.
- Close-in (1 to 100 Hz) flicker of LVCMOS buffers is not published; measured on the
  bench against the OCXO. **(bench)**

## OCXO PPS
A 74LVC1G74: D = OCXO_PPS_PIO, CLK = fan-out Y6 (via 15 ohm), Q = OCXO_PPS, PRE and CLR
high, Q-bar open. The PIO changes D synchronously to the MCU clock, which comes from the
OCXO through the PLL; the firmware places the D edge mid-cycle of the 10 MHz so setup
(and hold) times are met and the chosen edge is unambiguous (the 150 MHz system clock
gives 15 steps per 100 ns).

## Control voltage

### Topology (changed from the profile, with reasons)
```
REF7040 --> OPA2387#1A (follower) --> VREF_BUF --> DAC8830 coarse, DAC8830 fine
DAC coarse --> OPA2387#1B --> 1.00 k --+
DAC fine   --> OPA2387#2A --> 100 k  --+-- EFC_SUM --> 47.0 k --+-- OPA2387#2B --> 100 R --> EFC pin
                                                              2 x 220 nF C0G               10 nF C0G
```
1. **Output buffer after the RC (as in r5's topology, not "the RC at the pin").** The
   OCXO's EFC input is only ">= 100 kohm". 47 kohm in series with it would divide the
   control voltage by up to a third, and the division would follow the input's
   temperature and unit-to-unit spread. A follower (OPA2387 B of the second dual)
   drives the pin through 100 ohm; 10 nF C0G at the pin shunts RF pickup (1 us).
2. **The reference is buffered.** The DAC8830's reference input impedance depends on
   the code (minimum 9 kohm at 8555h) and "the reference pin should be driven from a
   low impedance source" (SLAS449D p. 21). With two DACs on one reference, the REF7040's
   load regulation (5 ppm/mA) would otherwise couple one DAC's code into the other's
   output.
3. **Two OPA2387 (one BOM line) instead of OPA2387 + OPA387.** Four followers are
   needed (reference, coarse, fine, output). The fine path is attenuated 100 times, so
   its amplifier's noise does not matter; the same zero-drift part everywhere is
   simplest. The OPA387 (SOT-23-5) or OPA388 would serve for the fine path equally.
4. **The filter capacitor: 2 x 220 nF C0G, not 2.2 uF.** No 2.2 uF C0G MLCC exists
   (the largest common C0G parts are 0.22 to 0.47 uF in 1206 to 2220); a film capacitor
   would need a large through-hole or 2416 part. With 47 kohm and 440 nF: tau 21 ms,
   fc 7.7 Hz. The filter only removes DAC update steps and wideband noise; the loop
   time constant (100 to 1000 s) is in firmware, and nothing below 0.1 Hz is filtered
   by any practical RC. A larger R (220 kohm for tau 0.1 s) buys nothing: its own
   thermal noise and the IB x R offset grow (table below).

### Values
- Weights: a = 100k / (1k + 100k) = 0.9901. EFC = a Vc + (1 - a) Vf.
- Coarse LSB: 4.096 V / 65536 x a = 61.9 uV (6.2e-11 at 1 ppm/V).
- Fine LSB: 4.096 V / 65536 x 0.0099 = 0.62 uV (6.2e-13); fine span 40.6 mV (+/- 20 mV,
  +/- 20 ppb), about 650 coarse steps of overlap.
- Summing and filter resistors: YAGEO RT0603BRD (thin film, 0.1 %, 25 ppm/C), placed
  together. Ratio drift: dEFC = (Vc - Vf) a (1 - a) d(ratio); with a 50 ppm/C worst
  mismatch and |Vc - Vf| = 2 V, 1.0 uV/C (1e-12/C); with the firmware keeping the fine
  DAC near the coarse voltage it is a few tens of nV/C. The 10 ppm/C grade
  (RT0603BRB) halves it but was out of stock at LCSC.
- Offset from the output buffer's bias current: 150 pA max x 47 kohm = 7 uV (7e-12),
  static, taken out by the loop.
- REF7040: VIN = +5V_REF (dropout 250 mV at 5 mA), EN tied to VIN, OUTS joined to OUTF at
  the output capacitor, COUT 10 uF (stable 1 to 100 uF), CIN 100 nF (SNAS781G 9.4.1
  asks for one bypass capacitor of 0.1 to 10 uF, and the specifications are tested with
  0.1 uF; the earlier parallel 1 uF went, and each DAC's 1 uF sits on the same rail
  beside it). Its output
  capacitor is X5R: TI notes the piezoelectric (microphonic) contribution of class II
  capacitors in SNAS781G; a C0G or film part of 1 uF or more would avoid it. **(bench)**
- Power-up: both DAC8830 reset to code 0, so EFC starts at 0 V (OCXO at its low end)
  until the firmware writes the stored centre.

### Noise budget, 0.1 to 10 Hz, at EFC = 2.2 V, K = 1e-6/V
Computed with `p-p = 6.6 x rms`; sources upstream of the RC are attenuated by the RC's
share of the 0.1 to 10 Hz band (an approximation: 1/f sources lose less).

| Source | 47k / 2.2 uF (profile) | **47k / 0.44 uF (chosen)** | 220k / 0.44 uF |
|---|---|---|---|
| REF7040 0.23 ppm p-p x 2.2 V | 0.23 uVpp | 0.42 | 0.24 |
| DAC8830 coarse, 10 nV/rtHz | 0.09 | 0.17 | 0.10 |
| OPA2387 coarse buffer, 177 nVpp | 0.08 | 0.15 | 0.08 |
| OPA2387 reference buffer (x 2.2/4.096) | 0.04 | 0.08 | 0.05 |
| Fine path x 0.0099 | 0.01 | 0.01 | 0.01 |
| Filter resistor, thermal | 0.27 | 0.49 | 0.59 |
| OPA2387 output buffer, 177 nVpp | 0.18 | 0.18 | 0.18 |
| **RSS** | **0.42 uVpp** | **0.71 uVpp (7e-13 p-p, 1.1e-13 rms)** | 0.68 |
| IB x R offset (150 pA) | 7 uV | 7 uV | 33 uV |

Without crediting the RC for any upstream attenuation the chosen network gives about
0.8 uVpp. Either way it matches the profile's 0.66 uVpp (6.6e-13 p-p) and is well below
the OCXO's own 1 s stability. Above 10 Hz, 28 nV/rtHz of resistor noise at 10 Hz/V
gives phase noise near -154 dBc/Hz at 10 Hz offset, 34 dB under the OCXO's -120.

## Temperature sensors
TMP117 at 0x48 (ADD0 = GND, at the OCXO's flank) and 0x4A (ADD0 = SDA, by the REF7040 and
DACs), on +3V3, 100 nF each, ALERT not connected. The thermal pad (pad 7) is left
unconnected, as TI recommends for accuracy (SNOSD82D 11.1); KiCad's TMP117 symbol has
no pin 7, so the symbol is drawn.

## Current per rail (this sheet)
| Rail | Load | Typical | Max |
|---|---|---|---|
| +5V_OCXO | OCXO | 250 mA steady (230 measured) | 600 mA at start |
| +5V_REF | REF7040 IQ 4 / 6.5 mA, reference buffer load (two DACs >= 9 k: 0.9 mA), 4 op-amps x 0.57 mA, DACs 5 uA | 7.5 mA | 10 mA |
| +3V3_CLK | LMK1C1108 at 10 MHz (core and 8 outputs, scaled from 15 mA + 6 mA/output at 100 MHz), LVC1G125, LVC1G74 | 8 mA | 25 mA |
| +3V3 | 2 x TMP117 | 0.01 mA | 0.3 mA (conversion) |

## Part choices and alternatives
| Function | Part | LCSC | Alternative |
|---|---|---|---|
| OCXO buffer | SN74LVC1G125DBVR | C23654 | SN74LVC1G34, SN74LVC1G17 (Schmitt, better for a sine) |
| Fan-out | LMK1C1108PWR | C2868241 | two LMK1C1104 |
| Retime FF | SN74LVC1G74DCUR | C70285 | Nexperia 74LVC1G74DC (C503431) |
| Reference | REF7040QDGKR | none at LCSC (only the LCCC REF7040QFKHT, C17702280, 4 pcs): Digi-Key | REF5040 (C2876407; about 10x the noise) |
| DACs | DAC8830ICDR (+/-1 LSB INL) | C527455 (274 in stock) | DAC8830IBD/ID, AD5541A |
| Op-amps | OPA2387DGKR x 2 | C2861203 | OPA2388, OPA387 for the fine path |
| Sensors | TMP117AIDRVR | C699536 | TMP119 |
| Filter C | GRM31C5C1H224JE02L (220 nF C0G 1206) x 2 | C464977 | film (PPS) if a larger tau is wanted |

## Unverified and open items
- The OCXO's pin positions and pin diameter (measure the unit); its output waveform on
  the owner's unit; its EFC input impedance and slope (>= 100 kohm, about 1 ppm/V).
- REF7040QDGKR is not stocked at LCSC: hand-placed or consigned to JLCPCB.
- LVCMOS buffer close-in phase noise (LMK1C1108, LVC1G125) against the OCXO.
- The DAC chip selects idle wherever the MCU leaves them during reset (the RP2350's
  reset pull-downs select both DACs, harmlessly while SCLK is idle). If the `mcu` sheet
  wants them deselected at reset, 10 kohm pull-ups (<= 10 kohm, against the RP2350's
  pull-downs) can go on DACC_CS_N and DACF_CS_N.
- Nets this sheet uses that other sheets drive or read (single-pin when this sheet is
  built alone): CLK_OCXO_XIN, TDC1_REFCLK, TDC2_REFCLK (to `measure`), OCXO_PPS (to
  `measure`, `pi`), OCXO_PPS_PIO, DACC_CS_N, DACF_CS_N, SPI1_SCK, SPI1_MOSI, I2C_SCL,
  I2C_SDA (from `mcu`).

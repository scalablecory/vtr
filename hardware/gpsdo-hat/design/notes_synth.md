# Sheet `synth`: design notes

The Si5340 ensemble synthesizer, the ensemble PPS retime flip-flop, the four SMA
outputs and the two header 10 MHz gates. Source: `sheet_synth.py` (it shares the part
helpers and the passive table of `sheet_ocxo.py`).

Datasheets (downloaded 2026-12-12, read with `pdftotext -layout`):

| Part | Document | Table used |
|---|---|---|
| Si5340 | Skyworks Si5341/40 Rev D data sheet, Rev. 1.1 (30 Nov 2021) | 2 Ordering Guide, 5.2 to 5.4, 9.1 Pin Descriptions, 10.2, 11.1 Land Pattern |
| Si5340 | Skyworks Si5341/40 Rev D Family Reference Manual, Rev. 1.3 (7 Dec 2021) | 4.1 to 4.3 (inputs), 5.3.4 to 5.3.7 (LVCMOS), 8.1 (I2C), 12.2 to 12.4 (supplies, vias) |
| LMK1C1102 | TI SNAS791D (Feb 2022) | Figure 6-1, Table 6-1, 6.x |
| 74LVC125A | Nexperia product data sheet Rev. 11 (12 Feb 2024), from LCSC (C282343) | Table 2 Pin description, Fig. 5 (DHVQFN14 centre pad), Table 3, 9 Static characteristics |
| SN74LVC8T245 | TI SCES584D (May 2026) | Table 4-1 Pin Functions (PW), 5.1 Absolute Maximum Ratings, 5.3 Recommended Operating Conditions (notes 3, 4), 5.5 Electrical Characteristics, Table 7-1 |
| YC124 array | YAGEO YC/TC 124 data sheet (from LCSC, C728709) | dimensions (2.0 x 1.0 mm convex), ratings (62.5 mW per element) |
| SN74LVC1G74 | TI SCES794G | Pin Functions |
| TPD1E10B06 | TI SLLSEB1G (Aug 2024) | Table 4-1 Pin Functions, 5.6 Electrical Characteristics, DYA0002A drawing |
| Amphenol 132289 | Amphenol RF drawing for 132289 (the link in KiCad's footprint) | |

Considered and not used: SN74AHCT1G125 (SCLS378P; recommended IOH only 8 mA, see the
PPS section) and SN74LV1T125 (SCLS745D, Mar 2024: TTL-level inputs at 5 V, but its
recommended output current at 5 V is also 8 mA). The first drafts' single-gate drivers
(three SN74LVC1G125, SCES223U, per 10 MHz output; four SN74LVC1T45, SCES515N, per PPS
output, each with its own bypass capacitors and resistors) were replaced by one
multi-gate package and one resistor array per output to cut the part count (24 parts
per PPS output and 18 per 10 MHz pair became 4 and 3).

Both Skyworks documents downloaded directly from skyworksinc.com.

## Si5340
- **Variant: Si5340B-D-GM.** Grades A and B are "integer and fractional"; C and D are
  integer only. The DCO steps (FINC/FDEC, 1e-12) need fractional MultiSynths, so A or B.
  B covers 0.0001 to 350 MHz, enough for 10 MHz outputs and cheaper than A (1028 MHz).
  LCSC C3607873 lists it with **0 in stock** on 2026-12-12 (Digi-Key and Mouser stock
  it): consign or hand-place.
- **Supplies.** VDD (pins 21, 32, 39, 40) = +1V8_SYN; VDDA (8, 9), VDDO0..3 (18, 23,
  29, 34) = +3V3_CLK; VDDS (26) = +3V3_CLK. Each supply pin has its own 1.0 uF 0402,
  which RM 12.2 calls "sufficient unless the power supply has very high noise"; the
  earlier 10 uF on VDD and VDDA went (the RM asks for none, and both rails come from
  TPS7A94s with 10 uF at their outputs). Each supply group
  (VDD, VDDA, VDDO) enters through a 0603 0 ohm link that can become a ferrite (RM
  12.2's optional series part). No sequencing is required (RM 12.4).
- **Ground pad** = pad 45, KiCad's QFN-44 7x7 EP 5.2 with 27 thermal vias (RM 12.3: at
  least 25). Land pattern check against data sheet Table 11.1: datasheet pads 0.30 x
  0.85 mm on a 6.90 mm span (outer edge 3.875 mm from centre), EP 5.30 mm; KiCad's
  pads 0.25 x 1.075 mm with the same outer edge, EP 5.2 mm. Accepted: within the lead
  (b 0.18 to 0.30, L 0.30 to 0.50) and EP (5.10 to 5.30) tolerances.
- **Reference input IN0**, single-ended LVCMOS 3.3 V, "Standard AC-Coupled
  Single-Ended" (RM Figure 4.2):
  - RS: the fan-out's 15 ohm on `ocxo` (with the LMK1C1108's 50 ohm output impedance).
  - R1 / R2: Skyworks gives 267 / 845 ohm for a 3.3 V driver to keep INx under
    3.6 Vpp_se. E24 stock parts 270 / 820 ohm: 3.3 V x 820 / (65 + 270 + 820) =
    2.3 Vpp at the pin, inside 0.1 to 3.6 Vpp (data sheet Table 5.3).
  - C1 = 6 pF C0G across R1 for the slew rate, as the figure suggests.
  - R2's lower end AC-grounded by 100 nF; 100 nF into IN0 (0.16 ohm at 10 MHz, under the
    ~20 ohm the note allows); IN0b AC-coupled to ground by 100 nF.
  - 10 MHz is the bottom of the IN0 range (10 to 250 MHz single-ended, Table 5.3); slew
    >= 400 V/us is met by the LMK1C1108's sub-ns edges.
- **XA/XB:** with an input clock as the PLL reference the XAXB input is unused and
  powered down: XA and XB floating, X1 and X2 disconnected (Table 9.1, RM 4.1.2).
- **Unused inputs** IN1, IN2, FB_IN: disabled by register (0x0949) and left floating
  (RM 4.2, 4.3). IN_SEL0/1 floating (register-selected input; internal pull-ups). Pin 22
  NC.
- **Serial interface: I2C.** I2C_SEL tied to +3V3_CLK (its internal pull-up already
  selects I2C; tied high so it reads 1 in both IO voltage modes; its rating is 3.8 V).
  A1 = A0 = GND: address **0x74** (1110 1 A1 A0, RM Figure 8.3). Pull-ups (1 k to
  4.7 k) on `mcu`. The firmware's first write is IO_VDD_SEL (0x0943[0]) = 1 so the
  control and status thresholds are 3.3 V (default 1.8 V).
- **Control.**
  - RSTb = SYN_RST_N, internal ~20 kohm pull-up to the IO voltage. While the RP2350 is
    in reset its pull-down (36 to 113 kohm) holds the pin near 1.2 V, at the threshold
    in the default 1.8 V mode: the Si5340 may stay in reset until the MCU drives the pin
    high. Harmless (the MCU loads the registers after boot anyway).
  - OEb = SYN_OE_N, internal ~20 kohm pull-down. The interface asks for a pull-up
    (outputs off at reset) and the RP2350 pulls the line down at reset too, so the
    pull-up must win against 20 k || 36 k = 12.9 k: **2.2 kohm** gives 2.8 V, above
    0.7 x 3.3 V = 2.31 V. (10 kohm would give 1.85 V: outputs on in the 3.3 V mode.)
  - INTRb = SYN_INT_N, push-pull.
  - LOLb and LOS_XAXBb are left open (their test points went): INTRb reaches the MCU,
    and the same flags are in the live and sticky status registers 0x000C and 0x0011
    (RM 4.5.1).
- **Outputs**, LVCMOS 3.3 V, OUTx_CMOS_DRV = 3 (22 ohm, the setting Skyworks recommends,
  RM 5.3.5), 27 ohm series each (about 50 ohm). OUT0 = ENS_10M, OUT1 = ENS_PPS_CLK
  (local), OUT2 = ENS_10M_RB. OUT3 is unused: powered down by register and left open
  (RM 5.3.9, "Unused outputs may be left unconnected"; its test point and 27 ohm went).
  The complementary OUTxb pins are left open; the firmware can disable them or set them
  in phase (RM 5.3.7).
- **Ensemble PPS:** 74LVC1G74, D = ENS_PPS_PIO, CLK = OUT1, Q = ENS_PPS. The same timing
  note as the OCXO PPS applies: the PIO is clocked from the OCXO, OUT1 is the OCXO
  steered by up to a few ppb, so the D edge drifts against OUT1 by under 1 ns per
  second; the firmware keeps it mid-cycle.

## 10 MHz SMA outputs (OCXO 10 MHz, ensemble 10 MHz)
- **Driver:** one Nexperia 74LVC125ABQ (quad 3-state buffer, DHVQFN-14 2.5 x 3 mm,
  LCSC C282343) at 3.3 V, all four gates driven by the same input with their OE tied
  low, each through one element of a 4 x 180 ohm 1 % array (YAGEO YC124-FR-07180RL,
  C728709) into the summing node. The array sits by the buffer; the centre pad is
  grounded (Fig. 5 note: "should remain floating or connected to GND").
  - Output resistance at 3.3 V: about 10 to 15 ohm typical; worst case from Table 6
    (VOH >= 2.2 V at -24 mA, VCC 3.0 V) (3.0 - 2.2) / 24 mA = 33 ohm. Source:
    (180 + 12) / 4 = 48 ohm typical, (180 + 33) / 4 = 53 ohm worst (was (140 + 12) / 3
    = 51 ohm with three LVC1G125).
  - Each gate carries at most 1.65 V / (48 + 50 ohm) / 4 = 4.2 mA into the AC-coupled
    50 ohm load, far inside the 24 mA Table 6 is specified at (absolute maximum
    +/-50 mA, Table 4).
  - Edges: the same LVC output stage as the LVC1G125 (tpd 2.5 ns typ at 3.3 V into
    50 pF); the filter sets the waveform at the SMA.
- **DC block:** 100 nF ahead of the filter, so the gates see no DC load and the SMA has
  no DC (the profile's driver had none; a 0-to-3.3 V square into 50 ohm would put
  0.8 V DC on the cable).
- **Filter:** 7th-order Butterworth, 50 ohm, fc 14 MHz, shunt-C first (4 C, 3 L):
  g = 0.445, 1.247, 1.802, 2.000, 1.802, 1.247, 0.445; C = g / (2 pi fc R0),
  L = g R0 / (2 pi fc).

  | Element | Ideal | Chosen (E-series) | Part |
  |---|---|---|---|
  | C1 | 101.2 pF | 100 pF C0G 0402 | FH 0402CG101J500NT, C1546 |
  | C7 | 101.2 pF | 91 pF C0G 0402 + the ESD diode's 12 pF | FH 0402CG910J500NT, C44548 |
  | L2, L6 | 709 nH | 680 nH 0805 wirewound | FH FHW0805UFR68JST, C393987 |
  | C3, C5 | 409.7 pF | 390 pF C0G 0402 | Murata GRM1555C1H391JA01D, C76967 |
  | L4 | 1137 nH | 1.2 uH 0603 wirewound | FH FHW0603UF1R2JST, C393979 |

  Response (ABCD cascade between 50 ohm terminations, script below):

  | f | ideal | chosen, lossless | chosen, Q = 30 |
  |---|---|---|---|
  | 10 MHz | -0.04 dB | -0.14 dB | -0.71 dB |
  | 14 MHz | -3.01 | -2.89 | -3.98 |
  | 20 MHz | -21.7 | -20.2 | -20.9 |
  | 30 MHz | -46.3 | -44.8 | -45.1 |
  | 50 MHz | -77.4 | -76.0 | -76.1 |

  -3 dB at 14.06 MHz (lossless), 13.4 MHz with Q = 30 inductors.
- **Level:** a 3.3 V square from a 50 ohm source into 50 ohm has a fundamental of
  (4/pi) x 1.65 V / 2 = 1.05 V peak: +10.4 dBm; after the filter +9.7 dBm (Q 30).
  Harmonics at the SMA: 3rd -54 dBc, 5th -89 dBc, 7th -113 dBc.
  With the quad driver's source (same script, Q 30, C7 91 + 12 pF): 48 ohm gives
  +9.9 dBm, f-3dB 13.49 MHz, 3rd -54.1 dBc, 5th -89.5 dBc; 53 ohm gives +9.4 dBm,
  13.35 MHz, -53.8 and -89.6 dBc. Within 0.3 dB of the 51 ohm design.
- Inductor Q at 10 MHz is not in the FH listings (assumed >= 20; the 0603 1.2 uH has
  1.7 ohm DCR, about 0.1 dB). **(bench)**
- **C7 and the ESD diode:** the TPD1E10B06 at the SMA adds CIO = 12 pF typ (5.6, at
  2.5 V and 1 MHz), in parallel with C7. C7 is 91 pF so the sum (103 pF) stays at the
  ideal 101 pF. With Q = 30 inductors:

  | C7 at the SMA | f-3dB | S21 at 10 MHz | return loss at the SMA, 10 MHz | 3rd | 5th |
  |---|---|---|---|---|---|
  | 100 pF, no diode (before) | 13.43 MHz | -0.71 dB | 15.5 dB | -53.9 dBc | -89.3 dBc |
  | 100 pF + 12 pF | 13.46 | -0.73 | 14.7 | -54.3 | -90.1 |
  | **91 pF + 12 pF (chosen)** | 13.44 | -0.71 | 15.3 | -54.0 | -89.5 |

  The diode's capacitance is a typical value with no published tolerance, and the
  filter barely depends on it (the 100 + 12 pF row): no bench trim is expected.

Method (scratch Python scripts, not kept): cascade the ABCD matrices of the shunt
admittances Y = sC and the series impedances Z = sL + wL/Q, then
S21 = 2 / (A + B/R0 + C R0 + D) with R0 = 50 ohm; -3 dB found by bisection; the
return loss at the SMA from Zout = (D R0 + B) / (C R0 + A) with the source end
terminated in 50 ohm.

## PPS SMA outputs (GNSS PPS, ensemble PPS)
- **Driver:** one SN74LVC8T245PWR per output (TSSOP-24, LCSC C27643), four of its bits
  in parallel, each through one element of a **4 x 180 ohm** 1 % array (YC124-FR-07180RL,
  the same part as the 10 MHz drivers) into the SMA node. A port at +3V3_CLK (the input;
  DIR tied to VCCA = A to B, OE tied low, Table 7-1), B port at +5V_SYS (the output).
  The A input's thresholds follow VCCA (VIH 2.0 V at VCCA 3.0 to 3.6 V, 5.3), so the
  3.3 V PPS drives it; the B output swings 0 to 5 V: the level translation the profile
  asks for (5 V into a high impedance, about 2.5 V into 50 ohm) is kept. Bits 5 to 8 are
  unused: their A inputs are grounded (5.3 note 3, "unused ... inputs must be held at
  logic HIGH or LOW"), their B outputs open. One 100 nF on VCCA and one on VCCB (pins
  23 and 24 are adjacent). This replaces four SN74LVC1T45 per output, which had the same
  B-port drive (both SCES515N and SCES584D give -32/+32 mA at 4.5 to 5.5 V).
- **Per-gate current against the recommended limit** (SCES584D 5.3: IOH/IOL = -32 /
  +32 mA at VCCO 4.5 to 5.5 V; 5.1 absolute maximum IO = +/-50 mA continuous, and
  +/-100 mA through each VCCA, VCCB and GND pin):
  - Output resistance at 5 V: from 5.5, VOH >= 3.8 V at -32 mA and 4.5 V, so at most
    (4.5 - 3.8) / 32 mA = 22 ohm; the source is (180 + 10..22) / 4 = 47.5 to 50.5 ohm.
  - Into 50 ohm (terminated cable): 5 V / (50 + 49) = 50 mA in all, **12.6 mA per
    gate, 39 % of the 32 mA recommended limit**. Pulse 2.5 V at the load (5 V into a
    high impedance).
  - Into a short at the SMA: 5.5 V (VCC max) / 190 ohm = **29 mA per gate, still inside
    the 32 mA limit**, so a shorted cable is within the recommended conditions too. The
    package then carries 116 mA, shared by two VCCB pins (58 mA each) and three GND
    pins, inside the 100 mA per pin rating. Each array element dissipates
    (29 mA)^2 x 180 ohm = 0.15 W while the pulse is high (100 ms per second: 15 mW
    average against 62.5 mW), the same as the discrete 180 ohm resistors before.
  - Edges: the same LVC B-port output stage as the LVC1T45 (SCES584D 5.9: A to B tpd
    0.5 to 4.4 ns at VCCA 3.3 V, VCCB 5 V).
  - Why not the others: the SN74AHCT1G125 (the first draft) and the SN74LV1T125 both
    specify only 8 mA at 5 V, so a 50 ohm load needs 6 or more gates; the SN74LVC1G125
    at 5 V has VIH = 0.7 x VCC = 3.5 V and does not accept a 3.3 V input.
- **ESD:** one TPD1E10B06 at the SMA (see "ESD protection").
- +5V_SYS during the pulse: 2 outputs x 50 mA = 100 mA (into 50 ohm loads, 100 ms high
  per second: 10 mA average).

## ESD protection (all four SMAs)
**TPD1E10B06DYAR** (TI, LCSC C3712135), one per output SMA, from the SMA centre pin to
ground next to the connector:
- Bidirectional: VRWM 5.5 V either way, VBR >= 6 V, leakage <= 100 nA at 5 V, CIO 12 pF
  typ, clamp 10 V at 1 A (8/20 us), IEC 61000-4-2 +/-30 kV contact (SLLSEB1G 5.6).
- Bidirectional rather than a unidirectional 5 V diode because the 10 MHz sine swings
  to -1.05 V (a unidirectional diode would conduct its forward half and clip it); the
  PPS (0 to 5 V) is inside 5.5 V too, so one part serves all four outputs.
- 12 pF on the PPS line with the 50 ohm source: 2.2 x 25 ohm x 12 pF = 0.7 ns added
  to the edge (25 ohm = source parallel with the load), below the LVC8T245's own edge.
- Behind the diode: on the PPS outputs the 180 ohm array elements limit what reaches a B pin
  during a clamp event ((10 V - 5.5 V) / 180 ohm = 25 mA per gate at 1 A); on the sine
  outputs the filter's inductors and the DC block sit between the diode and the gates.
- Pins 1 and 2 are interchangeable (Table 4-1); the board puts pin 1 on the signal.
  Footprint: KiCad's D_SOD-523 (TI's DYA0002A is "SOT (SOD-523)", 1.6 x 0.8 mm).

## Header 10 MHz gates
LMK1C1102 (synchronous output enable 1G: outputs start and stop on full cycles, no runt
pulses). CLKIN = OCXO_10M_HDR or ENS_10M, 1G = HDR_OCXO10M_EN / HDR_ENS10M_EN, held
low at reset by 1G's internal 300 kohm pull-down (SNAS791D Table 6-1) and the RP2350's
reset pull-down (36 to 113 kohm): the board's 10 kohm pull-downs were a third, duplicate
pull and went. A floating or late enable only puts 10 MHz on two Pi GPIO inputs through
the translator, which is harmless. Y0 through 15 ohm
to OCXO_10M_GATED / ENS_10M_GATED, Y1 open (SNAS791D: unused outputs may float). 100 nF
at VDD.

## SMA connector
**Amphenol RF 132289**, edge-mount SMA jack, the board's one SMA part (the `gnss`
antenna jack uses it too); LCSC C3172723 (393 in stock on 2026-12-12). Footprint:
KiCad's `Connector_Coaxial:SMA_Amphenol_132289_EdgeMount` (pad 1 the centre pin, four
pads 2 the body; KiCad's Conn_Coaxial symbol: 1 In, 2 Ext). The first draft's Molex
73251-1150 (C841205, 10 in stock) is replaced.

## Current per rail (this sheet)
| Rail | Load | Typical | Max |
|---|---|---|---|
| +1V8_SYN | Si5340 IDD | 115 mA | 230 mA |
| +3V3_CLK | Si5340 IDDA | 120 mA | 130 mA |
| +3V3_CLK | Si5340 IDDO, 3 LVCMOS outputs at 10 MHz (22/30 mA each at 156 MHz) | ~30 mA | 90 mA |
| +3V3_CLK | 2 x 74LVC125A into two AC-coupled 50 ohm loads | 17 mA | 25 mA |
| +3V3_CLK | 2 x LMK1C1102, LVC1G74 | 6 mA | 20 mA |
| +3V3_CLK | 2 x LVC8T245 A side (ICCA, static) | < 0.1 mA | 0.05 mA |
| +5V_SYS | 2 x LVC8T245, PPS into 50 ohm (100 ms pulses) | 10 mA average, 100 mA during the pulse | 100 mA |

**+3V3_CLK totals about 185 mA typical and 300 mA worst from this sheet alone** (plus
about 25 mA from `ocxo` and the TDCs, TCXO and logic on `measure`). Resolved: the
`power` sheet feeds +3V3_CLK from a 1 A TPS7A9401.

## Firmware notes
- **Si5340: the first register write is IO_VDD_SEL (register 0x0943, bit 0) = 1**, before
  the configuration is loaded. The reset default (0) sets the serial interface's
  thresholds for a 1.8 V host (VDD); this board's I2C bus is 3.3 V, and RM section 8
  ("Serial Interface", Table 8.1) says a 3.3 V host must write the bit to the VDDA
  option.
- Outputs: OUTx_CMOS_DRV = 3 (22 ohm) on OUT0 to OUT2; the 27 ohm series resistors
  assume it. OUT3 is unconnected: power it down.
- LOLb and LOS_XAXBb have no test points: read the status registers (0x000C live,
  0x0011 sticky) or unmask them onto INTRb.

## Interface and power changes needed (for the owner / other sheets)
1. SYN_OE_N's pull-up is 2.2 kohm on this sheet (interfaces.md says "pull-up"; the
   value is set by the Si5340's internal pull-down and the RP2350's reset pull-down).
   The `mcu` sheet must not add another.
2. +5V_SYS: the PPS drivers draw up to 100 mA during the 100 ms pulse into two 50 ohm
   loads (unchanged from the first draft).

## Unverified and open items
- Si5340B-D-GM stock at LCSC (0 on 2026-12-12).
- The LCSC FH inductors' Q at 10 MHz; the filter's real response (measure S21).
- The PPS level into 50 ohm with four LVC8T245 bits in parallel (the output resistance
  is bounded at 22 ohm by the data sheet; the typical value is assumed near 10 ohm).
- The 10 MHz level with the 74LVC125A (its output resistance is bounded at 33 ohm;
  the typical value is assumed near 12 ohm).
- The TPD1E10B06's capacitance spread (typical only).
- Si5340 noise close in (1 to 100 Hz) is unpublished (r3): the ensemble 10 MHz is
  compared with the OCXO on the bench.
- Nets this sheet uses that other sheets drive or read (single-pin when built alone):
  ENS_10M_RB (to `measure`), ENS_PPS (to `measure`, `pi`), OCXO_10M_GATED and
  ENS_10M_GATED (to `pi`), ENS_PPS_PIO, SYN_RST_N, SYN_INT_N, SYN_OE_N, HDR_OCXO10M_EN,
  HDR_ENS10M_EN, I2C_SDA, I2C_SCL (`mcu`), GNSS_PPS (from `gnss`), and SYN_REFIN,
  OCXO_10M_DRV, OCXO_10M_HDR (from `ocxo`, so connected when both are built).

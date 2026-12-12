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
| SN74LVC1G125 | TI SCES223U | Pin Functions, 5.5 |
| SN74AHCT1G125 | TI SCLS378P (Mar 2024) | Table 4-1, 5.x |
| SN74LVC1G74 | TI SCES794G | Pin Functions |
| Molex 73251-1150 | Molex sales drawing 732511150_sd (via KiCad's footprint) | |

Both Skyworks documents downloaded directly from skyworksinc.com.

## Si5340
- **Variant: Si5340B-D-GM.** Grades A and B are "integer and fractional"; C and D are
  integer only. The DCO steps (FINC/FDEC, 1e-12) need fractional MultiSynths, so A or B.
  B covers 0.0001 to 350 MHz, enough for 10 MHz outputs and cheaper than A (1028 MHz).
  LCSC C3607873 lists it with **0 in stock** on 2026-12-12 (Digi-Key and Mouser stock
  it): consign or hand-place.
- **Supplies.** VDD (pins 21, 32, 39, 40) = +1V8_SYN; VDDA (8, 9), VDDO0..3 (18, 23,
  29, 34) = +3V3_CLK; VDDS (26) = +3V3_CLK (LOLb and LOS_XAXBb at 3.3 V). Each supply
  pin has its own 1.0 uF 0402 (RM 12.2), plus 10 uF on VDD and VDDA. Each supply group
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
  - LOLb and LOS_XAXBb to test points.
- **Outputs**, LVCMOS 3.3 V, OUTx_CMOS_DRV = 3 (22 ohm, the setting Skyworks recommends,
  RM 5.3.5), 27 ohm series each (about 50 ohm). OUT0 = ENS_10M, OUT1 = ENS_PPS_CLK
  (local), OUT2 = ENS_10M_RB, OUT3 = test point. The complementary OUTxb pins are left
  open; the firmware can disable them or set them in phase (RM 5.3.7).
- **Ensemble PPS:** 74LVC1G74, D = ENS_PPS_PIO, CLK = OUT1, Q = ENS_PPS. The same timing
  note as the OCXO PPS applies: the PIO is clocked from the OCXO, OUT1 is the OCXO
  steered by up to a few ppb, so the D edge drifts against OUT1 by under 1 ns per
  second; the firmware keeps it mid-cycle.

## 10 MHz SMA outputs (OCXO 10 MHz, ensemble 10 MHz)
- **Driver:** three SN74LVC1G125 in parallel at 3.3 V, 140 ohm each. The LVC1G125's
  output resistance at 3.3 V is about 10 to 15 ohm typical (from 5.5: VOH >= 2.3 V at
  -24 mA, VCC 3.0 V gives 29 ohm worst case): (140 + 12) / 3 = 51 ohm. Each gate carries
  at most 3.3 V / 2 / 152 ohm = 11 mA, inside +/-24 mA.
- **DC block:** 100 nF ahead of the filter, so the gates see no DC load and the SMA has
  no DC (the profile's driver had none; a 0-to-3.3 V square into 50 ohm would put
  0.8 V DC on the cable).
- **Filter:** 7th-order Butterworth, 50 ohm, fc 14 MHz, shunt-C first (4 C, 3 L):
  g = 0.445, 1.247, 1.802, 2.000, 1.802, 1.247, 0.445; C = g / (2 pi fc R0),
  L = g R0 / (2 pi fc).

  | Element | Ideal | Chosen (E-series) | Part |
  |---|---|---|---|
  | C1, C7 | 101.2 pF | 100 pF C0G 0402 | FH 0402CG101J500NT, C1546 |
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
- Inductor Q at 10 MHz is not in the FH listings (assumed >= 20; the 0603 1.2 uH has
  1.7 ohm DCR, about 0.1 dB). **(bench)**

Method (a short Python script, not kept): cascade the ABCD matrices of the shunt
admittances Y = sC and the series impedances Z = sL + wL/Q, then
S21 = 2 / (A + B/R0 + C R0 + D) with R0 = 50 ohm; -3 dB found by bisection.

## PPS SMA outputs (GNSS PPS, ensemble PPS)
- Three SN74AHCT1G125 at +5V_SYS (TTL input thresholds: VIH 2.0 V, so the 3.3 V PPS
  drives them), OE tied low, **120 ohm** each into the SMA.
- **Why 120, not the profile's 150 ohm:** the AHCT output is weak (specified only to
  8 mA: VOH >= 3.94 V at -8 mA, 4.5 V, i.e. up to 70 ohm worst case; about 25 to 35 ohm
  typical). With 150 ohm the source is (150 + 30) / 3 = 60 ohm and the pulse 2.3 V into
  50 ohm; with 120 ohm it is 50 ohm and 2.5 V (5 V into a high impedance).
- **Out of the recommended range:** into 50 ohm each gate sources 5 V / 100 ohm / 3 =
  17 mA for the pulse width, twice the 8 mA recommended (abs max 25 mA). It works, but
  VOH sags with the current. Alternatives if the bench shows it: four gates at 160 ohm
  (12.5 mA each), or two SN74LVC1T45 (32 mA at 5 V, a second supply pin) at 100 ohm.
  **(bench)**
- No ESD protection is on the SMA pins; an ESD diode (e.g. a 5 V TVS of a few pF) per
  output connector would protect the drivers from cable discharge. Not added: a decision
  for the layout pass.

## Header 10 MHz gates
LMK1C1102 (synchronous output enable 1G: outputs start and stop on full cycles, no runt
pulses). CLKIN = OCXO_10M_HDR or ENS_10M, 1G = HDR_OCXO10M_EN / HDR_ENS10M_EN with a
10 kohm pull-down (off at reset; the RP2350's own pull-down agrees), Y0 through 15 ohm
to OCXO_10M_GATED / ENS_10M_GATED, Y1 open (SNAS791D: unused outputs may float). 100 nF
at VDD.

## SMA connector
**Molex 73251-1150**, edge-mount SMA jack for 1.57 mm boards, 18 GHz; LCSC C841205
(**10 in stock** on 2026-12-12; four needed per board, so order spares or source from
Digi-Key/Mouser). Footprint: KiCad's `SMA_Molex_73251-1153_EdgeMount_Horizontal`, drawn
from the same Molex drawing (732511150_sd); the -1153 differs only in plating. The
JLCPCB-stocked alternatives found (Kinghelm KH-SMA-KE-Z C504007, BAT Wireless
BWSMA-KE-P001 C496550) have no dimensioned board-edge drawing for 1.6 mm boards (the
BAT drawing shows a 6.5 mm square flange with legs whose spacing does not match a
1.6 mm board), so they were not chosen. The antenna SMA (on `gnss`) should use the same
part.

## Current per rail (this sheet)
| Rail | Load | Typical | Max |
|---|---|---|---|
| +1V8_SYN | Si5340 IDD | 115 mA | 230 mA |
| +3V3_CLK | Si5340 IDDA | 120 mA | 130 mA |
| +3V3_CLK | Si5340 IDDO, 4 LVCMOS outputs at 10 MHz (22/30 mA each at 156 MHz) | ~40 mA | 120 mA |
| +3V3_CLK | 6 x LVC1G125 into two AC-coupled 50 ohm loads | 17 mA | 25 mA |
| +3V3_CLK | 2 x LMK1C1102, LVC1G74 | 6 mA | 20 mA |
| +5V_SYS | 6 x AHCT1G125, PPS into 50 ohm (100 ms pulses) | 10 mA average, 100 mA during the pulse | 100 mA |

**+3V3_CLK totals about 185 mA typical and 300 mA worst from this sheet alone** (plus
about 25 mA from `ocxo` and the TDCs, TCXO and logic on `measure`). The profile's
power budget (r5) assumed 40 mA for this rail; the TPS7A2033 is a 300 mA part. See
"Interface and power changes" below.

## Interface and power changes needed (for the owner / other sheets)
1. **+3V3_CLK is under-budgeted.** The Si5340's VDDA alone is 120 to 130 mA. Either
   give the Si5340 (VDDA + VDDO) its own 3.3 V LDO (another TPS7A20 33, 300 mA), or
   raise +3V3_CLK to a 500 mA part. The `power` sheet and the profile's power budget
   need the change; +1V8_SYN (TPS7A2018 from +3V3_CLK) adds its 115 to 230 mA to the
   same source.
2. SYN_OE_N's pull-up is 2.2 kohm on this sheet (interfaces.md says "pull-up"; the
   value is set by the Si5340's internal pull-down and the RP2350's reset pull-down).
   The `mcu` sheet must not add another.

## Unverified and open items
- Si5340B-D-GM and Molex 73251-1150 stock at LCSC (0 and 10).
- The LCSC FH inductors' Q at 10 MHz; the filter's real response (measure S21).
- AHCT drive at 17 mA per gate; the PPS level into 50 ohm.
- Si5340 noise close in (1 to 100 Hz) is unpublished (r3): the ensemble 10 MHz is
  compared with the OCXO on the bench.
- Nets this sheet uses that other sheets drive or read (single-pin when built alone):
  ENS_10M_RB (to `measure`), ENS_PPS (to `measure`, `pi`), OCXO_10M_GATED and
  ENS_10M_GATED (to `pi`), ENS_PPS_PIO, SYN_RST_N, SYN_INT_N, SYN_OE_N, HDR_OCXO10M_EN,
  HDR_ENS10M_EN, I2C_SDA, I2C_SCL (`mcu`), GNSS_PPS (from `gnss`), and SYN_REFIN,
  OCXO_10M_DRV, OCXO_10M_HDR (from `ocxo`, so connected when both are built).

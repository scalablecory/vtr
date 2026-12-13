# Power sheet: budget, calculations and part choices

Sheet `sheet_power.py`; passives and their sourcing in `parts_power.py` (shared with the
`pi` sheet). Datasheets were downloaded on 2026-12-12 and read with `pdftotext -layout`;
each symbol's comment names the URL, revision and table. LCSC numbers come from JLCPCB's
parts search the same day.

## Current budget (from +5V_SYS)

Loads are those `interfaces.md` puts on each rail. "Bound" uses datasheet maxima (and the
100 MHz figures where only those exist); "estimate" is what the configuration should draw.

| Rail | Load | Bound | Estimate | Source |
|---|---|---|---|---|
| +3V3_CLK (incl. +1V8_SYN) | Si5340 VDD (1.8 V core) | 230 mA | 115 mA | Si5341/40 Rev D datasheet Rev 1.1, Table 5.2: IDD 115 typ / 230 max |
| | Si5340 VDDA | 130 mA | 120 mA | same, IDDA |
| | Si5340 VDDO, 3 outputs, 3.3 V LVCMOS | 90 mA | 30 mA | 30 mA max each at 156 MHz; 10 MHz and 1 Hz draw far less |
| | AS6500 x 2 | 50 mA | 40 mA | DS000640 v4, Figure 9: 60 mW total at 5 MHz/1 MSPS, no maximum given (**unverified**) |
| | LMK1C1108 | 77 mA | 15 mA | SNAS814A 6.5: 21 mA core + 7 mA/output max at 100 MHz, 3.3 V |
| | LMK1C1102 x 2 (header gates) | 70 mA | 10 mA | same family, 100 MHz figures |
| | SiT5356 TCXO | 53 mA | 44 mA | SiT5356 datasheet, Idd 44 typ / 53 max |
| | 10 MHz SMA banks x 2 (3.3 V into 50 + 50 ohm) | 66 mA | 34 mA | 33 mA while high, 50 % duty |
| | flip-flops, pickers, muxes | 10 mA | 5 mA | LVC ICC 10 uA static plus switching |
| | **sum** | **776 mA** | **413 mA** | |
| +3V3 | RP2350, flash, logic, translators, TMP117 | 150 mA | 100 mA | profile |
| +3V3_GNSS | LC99T + antenna (TPS2553 at 130 mA) | 430 mA | 340 mA | profile |
| PPS SMA drivers (+5V_SYS direct) | 2 x SN74LVC8T245 (4 bits each), 5 V into 100 ohm | 100 mA | 10 mA | 50 mA each during the pulse |
| Boost input | OCXO 600 mA start / 250 mA steady at 5.0 V + 15 mA +5V_REF, out at 5.96 V, eff 0.88, in at 4.75 V | 880 mA | 370 mA steady | profile, TPS61089 efficiency curves |

Totals from 5 V: **bound 2.34 A** at the OCXO's start; **estimate 1.8 A** at the start and
**1.3 A steady**. The profile's "about 1.4 A at the start, 0.9 A steady" undercounts the
clock rail: it gives 3V3_CLK 120 mA and 1V8_SYN 150 mA, but the Si5340 alone draws
about 250 mA typ (VDD + VDDA). This is reported as a profile change (below). On a Pi 4B
(3 A supply, 0.6 A board, 1.2 A USB) or a Pi 3B (2.5 A) the HAT's 1.3 A steady is
marginal; on a Pi 5 with the 5 A supply it fits.

## Rails and their regulators

| Rail | Part | Why | Alternative |
|---|---|---|---|
| +3V3 | TLV75733PDRVR (1 A), EN tied to IN | profile; DRV (WSON-6) instead of DBV: RthJA 100 vs 231 C/W | DYD (SOT-23 with pad, 92.5 C/W, JLC stock 17k) needs a drawn footprint |
| +3V3_GNSS | TLV75733PDRVR, EN = GNSS_PWR_EN, 10k pull-up to +3V3 | profile; 10k because the RP2350's reset pull-down is 36 to 113 kohm (EN high threshold 1.0 V; 2.58 V worst case) | a buck (heat, below) |
| +3V3_CLK | **TPS7A9401DSCR** (1 A, 0.46 uVrms) | the proposed TPS7A2033 is a 300 mA part; the bound is 776 mA and the estimate 413 mA. TPS7A94 current limit 0.96 A min | TPS7A8300A (2 A, VQFN-20; JLC stock 19); TPS7A47 (1 A, 5x5) |
| +1V8_SYN | **TPS7A9401DSCR** from +3V3_CLK | TPS7A2018 (300 mA) covers the 230 mA max, but in SOT-23 (RthJA 187 C/W) 0.35 W is +65 C; TPS7A94 WSON-10 is 46 C/W. One part number for both clock rails | TPS7A2018 if the Si5340 configuration is shown to draw < 150 mA |
| +6V_BOOST | TPS61089RNRR, EN = OCXO_PWR_EN, 100k pull-down | profile | TPS61178 (sync to a divided OCXO clock) if the spur shows **(bench)** |
| +5V_OCXO | TPS7A4701RGWR, ANY-OUT 5.00 V, EN = OCXO_PWR_EN | profile; 1 A for the 600 mA start | TPS7A94 cannot take 6 V in (5.7 V max) |
| +5V_REF | **TPS7A4901DGNR**, 5.02 V, EN = OCXO_PWR_EN | TPS7A2050's VIN is 6.0 V max (recommended) and +6V_BOOST is 5.84 to 6.08 V, up to 6.14 V in PFM | TPS7A2050 with the boost set to 5.8 V (leaves the TPS7A47 0.6 V headroom) |

`OCXO_PWR_EN` drives the boost EN and both LDO ENs. With the boost off, +6V_BOOST sits at
+5V_SYS less a diode (TPS61089 8.3.2: the high-side body diode), so the LDOs have input
but are disabled by the same line, and EN never exceeds IN (TPS7A49: "VEN <= VIN").

## Calculations

**TPS2121 (power mux), SLVSEA3F.**
- Mode XCOMP (10.3), for the 5 us switchover: PR1 = +5V_PI x 10k/(23.2k+10k) = 0.301 x VIN1;
  CP2 = VBUS x 10k/(27.4k+10k) = 0.267 x VBUS. CP2 > VREF (1.10 V max) for VBUS > 4.11 V.
  IN1 (the Pi) is used while VIN1 > 0.888 x VBUS: 4.44 V at VBUS 5.0 V, 4.66 V at 5.25 V.
  Without VBUS (CP2 = 0): IN1 while PR1 > VREF, i.e. VIN1 > 3.52 V typ.
- Overvoltage on both inputs: 1.06 V x (44.2k + 10k)/10k = 5.75 V typ, 5.47 to 5.96 V over
  VREF 1.01 to 1.10 V. Below the 6.0 V absolute maximum of the TLV757P and TPS7A94; at the
  low corner (5.47 V) a USB source at its 5.5 V maximum would be refused.
- Current limit: ILM = 65.2 / RILM^0.861 (Equation 2) = 65.2 / 34^0.861 = 3.13 A typ. By the
  table rows for 29.8k (3 to 4 A) and 44.2k (2 to 3 A), about 2.6 to 3.6 A: above the 2.34 A
  bound with 12 % margin at the minimum.
- Soft start: CSS = 1 uF, 88 V/s at 5 V (Table 9-1): 57 ms ramp; inrush into about 150 uF
  is 13 mA.
- Hold-up at a switchover: 2.34 A x 5 us / (44 uF + about 60 uF of regulator inputs) = 0.11 V.
- ST: open drain, 10k to +3V3 (RST 6 to 20 kohm): high = the Pi's 5 V or no output.
- VBUS capacitance 4.7 uF (Type-C sink limit 10 uF). Input and output capacitors are one
  ceramic each (10 uF on IN1, 4.7 uF on IN2, 2 x 22 uF on OUT): section 11 asks for
  low-ESR X5R/X7R ceramics close to the pins and names no 100 nF, so the earlier
  parallel 100 nF on each went.
- Dissipation: 1.3 A^2 x 85 mohm = 0.14 W.

**V5_SYS_ADC.** 100k/100k: 5.5 V -> 2.75 V (below the 3.2 V the mcu sheet asks for), 10 nF.

**USB-C CC.** 5.1k Rd to ground; 10k to each ADC input. Windows (TUSB320 table, via R5):
0.70 to 1.16 V = 1.5 A, 1.31 to 2.04 V = 3 A.

**TPS7A94 (x 2), SBVS336C.** VOUT = INR/SS x RNR/SS, INR/SS = 150 uA +/-1 % (Equation 6):
3.3 V -> 22.0k, 1.8 V -> 12.0k, both 0.1 % 25 ppm thin film. FB_PG bottom 12.4k (100 %
current limit, 0.96 A min); top = 12.4k x (VOUT/0.2 V x 0.95 - 1): 187k (TI's Table 8-1
value) and 93.6k -> 93.1k. CNR/SS 4.7 uF, CIN and COUT 10 uF (6.3: 4.7 uF minimum,
10 uF nominal; no 100 nF in parallel, which the data sheet does not ask for). EN_UV tied to IN (1.22 V).
PG unused (open drain, left open).
Dissipation at the estimate: +3V3_CLK (5.1 - 3.3) x 0.41 A = 0.74 W, +34 C at 46 C/W;
at the bound 1.4 W, +64 C. +1V8_SYN 1.5 V x 0.12 A = 0.18 W.

**TLV757P (x 2), SBVS322C.** CIN 1 uF, COUT 10 uF (5.3: 1 to 200 uF; the earlier
parallel 0.1 uF is not asked for and went).
Dissipation: +3V3_GNSS (5.1 - 3.3) x 0.34 A = 0.61 W, **+61 C** at 100 C/W (JEDEC);
0.84 W, +84 C, with the antenna at its 130 mA limit. This is the hottest part on the sheet.

**TPS61089, SLVSD38C.**
- fSW: RFREQ = 4 (1/fSW - tDELAY VOUT/VIN) / CFREQ = 4 (2.0 us - 86 ns x 1.2) / 24 pF = 316k:
  500 kHz at 5.0 V in (497 kHz at 4.5 V). On-time at 5.25 V in: (1 - 5.25 x 0.9/6)/500 kHz
  = 420 ns > tON_min 180 ns.
- VOUT: R1 = (VOUT - VREF) R2 / VREF with R2 = 100k: 395k -> 392k, VOUT = 1.212 x 4.92 =
  5.96 V (5.84 to 6.08 V over VREF 1.188 to 1.236 V).
- Inductor: IDC = VOUT IOUT / (VIN eff) = 6 x 0.62 / (4.5 x 0.85) = 0.97 A; with L = 4.7 uH
  -30 %: IPP = 1 / (L (1/(VOUT-VIN) + 1/VIN) fSW) = 0.68 A; peak 1.31 A.
  Sunlord SWPA6045S4R7MT: 4.7 uH, Isat 5.5 A, Irated 3.3 A, 26 mohm.
- ILIM = 1 030 000 / RILIM = 2.5 A typ with 412k; minimum 1.7 A (0.8 A below) > 1.31 A;
  maximum 3.3 A < Isat.
- Output 3 x 22 uF 25 V 1206 (about 45 uF at 6 V).
- Compensation at fC = 10 kHz (fSW/10 = 50 kHz; fRHPZ = RO (1-D)^2 / (2 pi L) = 161 kHz,
  /5 = 32 kHz): R5 = 2 pi VOUT Rsense fC CO / ((1-D) VREF GEA) = 8.4k -> 8.45k;
  C5 = RO CO / (2 R5) = 27 nF; C6 = RESR CO / R5 = 27 pF -> 22 pF.
- BOOT 0.1 uF; VCC 2.2 uF (> 1 uF); VIN 0.1 uF + 22 uF.
- The forced-PWM TPS610891 is "Product Preview", so the PFM TPS61089 is used; with the OCXO
  drawing 250 mA or more the boost is in PWM. Its free-running 500 kHz has its 20th harmonic
  near 10 MHz; the spur is a bench item, as in the profile.

**LC filter.** 1 uH (SWPA4020S1R0NT, 38 mohm, Isat 4.78 A) into 22 uF + the LDO inputs:
f0 = 1 / (2 pi sqrt(1 uH x 30 uF)) = 29 kHz, about -50 dB at 500 kHz. Z0 = sqrt(L/C) =
0.18 ohm; a 0.22 ohm + 22 uF leg damps the peak. DC drop 0.62 A x 38 mohm = 24 mV.
One 100 nF at the filter output stays (the only one on +6V_FILT, against the boost's
switching edges above the 22 uF's self-resonance); the LDOs' inputs take their bulk
capacitors only.

**Decoupling rule on this sheet.** Each regulator gets the capacitors its data sheet
asks for (Table 4-1 of the TPS7A47, 6.3 of the TPS7A94 and TPS7A49, 5.3 of the TLV757P,
section 11 of the TPS2121); none of them asks for a 100 nF beside the ceramic bulk, so
the 13 such capacitors went. The TPS61089 keeps its 0.1 uF at VIN (9.2.2.6, "recommended
as close as possible to the VIN pin") and the 100 nF at VOUT (11.1: the output capacitor
must be close to VOUT and GND against SW overshoot).

**TPS7A4701 (+5V_OCXO), SBVS204G.** ANY-OUT (Equation 2): 1.4 V + 3P2V + 0P4V = 5.00 V,
SENSE to OUT, other program pins open. NR 1 uF, IN 10 uF, OUT 47 uF 10 V 1206 (about 20 uF
at 5 V; 10 uF minimum). Headroom 5.84 - 0.02 - 5.00 = 0.82 V minimum (dropout 307 mV max at
1 A). Dissipation 0.96 V x 0.6 A = 0.58 W at the start, +19 C at 32.5 C/W.

**TPS7A4901 (+5V_REF), SBVS121E.** VOUT = 1.185 V x (1 + 324k/100k) = 5.02 V; CFF 10 nF,
CNR/SS 10 nF, COUT 10 uF. Headroom 0.8 V at 15 mA (the "VIN >= VOUT + 1 V" condition of
the output range is not met at the low corner; dropout is 260 mV at 100 mA).

## Footprints (all KiCad's)

| Part | Footprint | Check |
|---|---|---|
| TPS2121 RUX | Texas_VQFN-HR-12_2x2.5mm_P0.5mm | RUX0012A example layout: power pads 0.4 x 1.05 at 0.7 pitch, signal 0.2 x 0.6 at 0.5, numbering matches |
| TPS7A94 DSC | Texas_DSC0010J | EP 1.65 x 2.4 and pitch match; KiCad's pads 0.85 x 0.28 vs TI's 0.6 x 0.24 |
| TPS61089 RNR | Texas_VQFN-RNR0011A-11 | drawn by KiCad from this datasheet; it puts a via in the SW pad (pad 11) |
| TPS7A47 RGW | Texas_RGW0020A_..._EP3.15x3.15mm | EP pad 21, 3.15 mm, as RGW0020A |
| TPS7A49 DGN | HVSSOP-8-1EP_3x3mm_P0.65mm_EP1.57x1.89mm | EP pad 9, 1.57 x 1.89, as DGN0008D |
| TLV757P DRV | WSON-6-1EP_2x2mm_P0.65mm_EP1x1.6mm | EP 1.0 x 1.6 as DRV0006A; KiCad's pads 0.375 x 0.4 vs TI's 0.45 x 0.3 |
| TPD4E05U06 DQA | USON-10_2.5x1.0mm_P0.5mm | DQA0010A |
| TPD1E10B06 DPY | Texas_DPY0002A_0.6x1mm_P0.65mm | DPY0002A |
| USB4105-GF-A | USB_C_Receptacle_GCT_USB4105-xx-A_16P_TopMnt_Horizontal | pad pitch 0.25/0.75/1.25/1.75/2.40 as the GCT drawing |
| Inductors | L_Sunlord_SWPA6045S, L_Sunlord_SWPA4020S | **unverified** against Sunlord's drawings (not downloaded) |

No footprint was drawn for this sheet.

## Sourcing

All parts have LCSC numbers. Low JLCPCB stock on 2026-12-12: TPS7A4701RGWR (C90084, 40 pcs,
$12), TLV75733PDRVR (C2868428, 37 pcs). USB4105-GF-A is listed as C3020560 ("12P" in the
listing's description; the part is the 16-position USB 2.0 receptacle).

## Unverified

- AS6500 current (no maximum in its datasheet); LMK1C110x at 10 MHz (scaled from 100 MHz).
- The boost's spur at 10 MHz and the LC filter's effect **(bench)**.
- Sunlord inductor land patterns; the inductors' datasheets were not downloaded (their
  Datasheet field is the LCSC product page).
- TPS2121 current-limit tolerance at 34k (interpolated between table rows).
- The +3V3_GNSS LDO temperature (0.6 to 0.84 W in a 2 x 2 mm package).

## Interface changes needed (not made: `interfaces.md` and the profile belong to the owner)

- `interfaces.md` +3V3_CLK: TPS7A9401 (not TPS7A2033); +1V8_SYN: TPS7A9401 (not
  TPS7A2018); +5V_REF: TPS7A4901 (not TPS7A2050).
- Profile, "USB-C and power": the rail table (3V3_CLK about 410 mA estimated, 780 mA bound,
  1V8_SYN inside it at 115 to 230 mA), the totals (1.8 A at the start, 1.3 A steady, 2.3 A
  bound) and the mux limit (3.1 A typ, not 1.2 A). The Pi 3B/4B supply margin is worse than
  the profile says.
- `+6V_FILT` is a local net (the LC filter's output feeding both LDOs); `+6V_BOOST` is the
  boost's output, used on this sheet only.

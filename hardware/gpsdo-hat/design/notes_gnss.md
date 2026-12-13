# Sheet gnss: notes

The Quectel LC99T(IA) receiver, its RF front end, the antenna supply and the UART switch.
Code: `sheet_gnss.py`; passive part numbers: `bom_gnss_measure.py`. Datasheets were read
on 2026-12-12; LCSC numbers and stock are from JLCPCB's part search that day.

## Sources
| Part | Document | Used for |
|---|---|---|
| LC99T(IA) | Quectel LC99T(IA) Hardware Design V1.0 (2024-01-25), [HD](https://quectel.com/content/uploads/2024/04/Quectel_LC99TIA_Hardware_Design_V1.0.pdf) | Figure 2 and Table 6 (pins), 3.2 (VCC, V_BCKP), 4.2 (RESET_N, BOOT), 4.3 (leakage), 5.2 (RF), Figure 21 (footprint), Tables 13 to 15 |
| B39162B2651P810 | RF360 B2651 data sheet v2.0 (2021-03-18) | pins (section 4), matching (section 5), pass bands, land pattern (Figure 2) |
| TPS2553 | TI SLVS841G (revised October 2026) | Table 5-1 (pins), equations (1) to (3) |
| TS5A23157 | TI SCDS165F (January 2019) | Pin Functions, Table 1 |
| 2N7002LT1G | onsemi 2N7002L/D Rev. 11 | SOT-23 pinout, VGS(th) 1.0 to 2.5 V |
| BAT54WS-7-F | Diodes DS30098 Rev. 14 | VF at 0.1 and 1 mA |
| ESD5Z3.3T1G | onsemi ESD5Z2.5T1/D Rev. 10 | VRWM 3.3 V, pin 1 cathode |
| ESD101-B1-02EL | Leiditech data sheet Rev 03.07.2021 | CJ 0.22 pF typ, VRWM 5 V |
| LQW15AN68NJ80D | Murata LQW15AN_80 specification (via LCSC) | 68 nH, SRF 2.5 GHz min, 320 mA, 1.128 ohm |

## Circuit and calculations
- **VCC** (+3V3_GNSS): TVS, 10 uF, 100 nF, 33 pF, as HD Figure 4.
- **V_BCKP** from +3V3 through a BAT54WS. VF is 240 mV at 0.1 mA and 320 mV at 1 mA, so at
  the module's 280 uA (312 uA peak) V_BCKP is about 3.0 V; at +3V3's low corner
  (3.2 V) it is still 2.9 V, inside 2.1 to 3.6 V. TVS, 4.7 uF, 100 nF, 33 pF (HD Figure 5).
  The diode also keeps the backup domain from back-feeding +3V3. V_BCKP is up before VCC,
  because +3V3 is always on and +3V3_GNSS is enabled later.
- **RESET_N**: 2N7002 open drain, gate GNSS_RESET with 100 kohm to ground. There is no
  external pull-up (the module has 10 kohm to V_BCKP; HD 4.2.1 forbids another). The
  firmware holds GNSS_RESET high for at least 100 ms. VGS(th) is at most 2.5 V, and 3.3 V
  of gate drive sinks the 0.3 mA pull-up easily.
- **BOOT**: the MCU reaches it through 1 kohm (GNSS_BOOT to GNSS_BOOT_PIN). The module
  drives the pin in normal operation (Figure 13), so the GPIO stays an input except
  during download entry (high for about 50 ms from VCC rise, Figure 14).
- **Outputs**: CLK_OUT and 1PPS through 33 ohm series resistors at the pins, to
  GNSS_CLK10 and GNSS_PPS. The PPS resistor is not in the request; it damps the long,
  multi-load GNSS_PPS net and adds a constant delay that is calibrated with the rest.
- **ANT_DET, ANT_SHORT, ANT_ON, VDD_RF, VCC_OUT**: not connected. HD Table 6 says "If unused,
  leave the pin N/C". Detection is done by the TPS2553 and the shunt.
- **Test pads** on TXD (net MCU_U1_RX), RXD (GNSS_RXD), BOOT (GNSS_BOOT_PIN) and RESET_N.

### RF chain (HD 5.2.1, Figure 16, in order)
SMA (Amphenol 132289, edge launch, 1.6 mm board) -> ESD101-B1-02EL (0.22 pF, below the
0.6 pF limit) -> the bias feed (68 nH LQW15AN68NJ80D to ANT_SHUNT_LO, with 100 pF C0G and
100 nF there; these are Quectel's L1, C4 and C5) -> 100 pF C0G DC block (C1) -> pi network
(C2 not mounted, R1 0 ohm, C3 not mounted) -> SAW circuit -> RF_IN.
- **Choke**: 68 nH has XL = 500 ohm at 1176 MHz and 690 ohm at 1610 MHz. Its SRF is at
  least 2.5 GHz, well above L1. It is rated 320 mA, above the TPS2553's 151 mA maximum
  limit. R2 (10 ohm in Quectel's figure) is the 10 ohm current shunt here.
- **SAW: B39162B2651P810 covers both bands.** It is a comb filter with pass bands
  1166-1254 MHz (L5/E5a/B2a, also L2) and 1545-1610 MHz (L1/E1/B1C/G1). Insertion loss is
  at most 1.6 dB at L5 and 2.6 dB at L1. It rejects 23 to 40 dB outside the bands
  (1710-2700 MHz: 22 to 30 dB min). So Quectel's suggestion is already dual band, and no
  other filter is needed.
- **SAW matching** (data sheet section 5): shunt Lp2 = 3.9 nH at the input (LQW15AN3N9C00D)
  and shunt Lp5 = 5.3 nH at the output. Murata makes no 5.3 nH, so 5.1 nH (LQW15AN5N1C00D)
  is fitted; the bench may move it to 5.6 nH.
- **Added: a second 100 pF DC block between the SAW output and RF_IN.** Lp5 shorts the
  SAW output to ground at DC, and HD does not say whether RF_IN is DC-blocked inside the
  module. 100 pF is about 1.3 ohm at 1.2 GHz. This deviates from Figure 16, which has no
  shunt inductor because it shows no filter part.
- Layout (for B6): the SAW circuit next to RF_IN; the choke, C4 and C5 by the connector
  with the choke's pad on the RF trace; 50 ohm GCPW; the RF trace under 10 mm.

### Antenna supply
+3V3_GNSS -> TPS2553 (EN = ANT_EN, 100 kohm pull-down: antenna off until the firmware
enables it; FAULT = ANT_FAULT_N, 10 kohm to +3V3) -> ANT_SHUNT_HI -> 10 ohm -> ANT_SHUNT_LO
-> 68 nH -> antenna.
- **Current limit**, SLVS841G equations (R in kohm, I in mA): IOS_nom = 23950 / R^0.977,
  IOS_max = 22980 / R^0.94, IOS_min = 25230 / R^1.016. For 130 mA nominal,
  R = (23950 / 130)^(1/0.977) = 208 kohm, so 210 kohm (E96) is fitted. That gives 129 mA
  nominal, 110 mA minimum and 151 mA maximum, matching the datasheet table's 110/130/150 mA at
  210 kohm. TPS2553 (not -1) keeps limiting rather than latching off; the firmware turns
  ANT_EN off on ANT_FAULT_N.
- **Shunt**: 10 ohm, 1206, 0.25 W. A short dissipates 151 mA^2 x 10 = 0.23 W until the
  firmware reacts. At 30 mA there is 0.3 V across the shunt.
- **Sensing**: both ends go through matched 2:1 dividers (10 kohm / 10 kohm, 1 %), each
  with 100 nF (5 kohm source, tau 0.5 ms), into ANT_ISENSE_HI and ANT_ISENSE_LO. The RP2350
  ADC reads only up to ADC_AVDD (about 3.27 V) and the shunt sits near 3.3 V, so it cannot
  read the ends directly. This uses the coordinator's "matched dividers on both ends"
  option, not a current-sense amplifier.
  - Current = 2 x (V_HI - V_LO) / 10 ohm. One ADC LSB (0.8 mV) is 0.16 mA.
  - 1 % resistors give up to about 1 % of 1.65 V (16 mV) of differential offset, which is
    3 mA. The firmware calibrates the offset with ANT_EN on and no antenna (or ANT_EN off).
    The LO divider draws 0.165 mA through the shunt, also an offset.
  - Open is below about 3 mA; normal is 5 to 40 mA; short is FAULT.
  - An INA180-class amplifier would give about 10x better resolution. It is an easy
    change if the bench shows the dividers are not enough.
- **Antenna voltage**: 3.3 V minus 0.085 ohm (switch) x I minus 10 ohm x I minus
  1.13 ohm (choke) x I. That is about 2.96 V at 30 mA. An antenna that needs 3.0 V or more
  will not run. Quectel's own circuit has the same 10 ohm.

### UART switch
TS5A23157 on +3V3, IN1 = IN2 = UART_SEL with a 100 kohm pull-down.
- UART_SEL low: PI_TXD_H -> MCU_U0_RX and MCU_U0_TX -> PI_RXD_H.
- UART_SEL high: PI_TXD_H -> GNSS_RXD and module TXD -> PI_RXD_H.

The module's TXD is the net MCU_U1_RX itself, so it always reaches the MCU. MCU_U1_TX
reaches GNSS_RXD through 1 kohm, so the Pi's TX through the switch (about 10 ohm) wins
when the switch selects the receiver. The firmware should still tri-state UART1 TX then.

## Current per rail
| Rail | Load | Typical | Worst |
|---|---|---|---|
| +3V3_GNSS | LC99T VCC (HD Table 15) | 285-290 mA | 300 mA |
| +3V3_GNSS | antenna (TPS2553 limit) | 20-40 mA | 151 mA |
| +3V3_GNSS | TPS2553 IQ, sense dividers | 0.5 mA | 0.5 mA |
| +3V3_GNSS | **total** | **about 320 mA** | **about 450 mA** |
| +3V3 | V_BCKP (280 uA running, 312 uA peak), FAULT pull-up when asserted (0.33 mA), UART_SEL pull-down when high (33 uA), TS5A23157 (< 1 uA) | 0.3 mA | 0.7 mA |

## Part choices and alternatives
- **SMA**: Amphenol RF 132289, edge launch for a 0.062 in board (LCSC C3172723, 393 in
  stock; KiCad's footprint SMA_Amphenol_132289_EdgeMount). The alternative is Samtec
  SMA-J-P-H-ST-EM1 (C5199907, also in KiCad). The clock sheet should use the same part;
  that sheet did not exist yet when this was written.
- **ESD**: ESD101-B1-02EL (Leiditech, C5139332, 8.7 k in stock; Infineon's original has no
  LCSC stock). The alternative is TPESD0P2RF-02LS (0.2 pF, DFN0603).
- **TVS on VCC and V_BCKP**: ESD5Z3.3T1G (C61148), as HD recommends a TVS on both.
- **V_BCKP diode**: BAT54WS (C124205). RB520S30 would drop less but leaks more.
- **Switch**: TS5A23157DGSR (C11133, 11 k in stock).

## Unverified, and open
- **The LC99T has no LCSC part.** JLCPCB lists it only as a global-sourcing entry
  (C9900165826, stock 0), so it is consigned or sourced; LCSC field is "-".
- **The B2651 has 0 stock** at JLCPCB (C22390703, extended), so order it ahead.
- The footprint is drawn from HD Figure 21, which Quectel calls "recommendations, not
  specifications". Dimensions were read off the drawing: pads 2.0 x 0.8 centred on the
  module edge, pitch 1.1, pad 1 2.55 mm from the top, 3.8 mm gap between pads 8 and 9.
  Quectel's reference design V1.1 (gated) was not seen.
- Whether RF_IN carries DC inside the module (hence the extra DC block).
- Whether the module flags anything when ANT_DET or ANT_SHORT float. Quectel allows N/C, and
  the internal pull state is not documented.
- No external voltage on the module's I/O while it is off (HD 4.3). Through 1 kohm,
  MCU_U1_TX, and with UART_SEL high the Pi's TX, can feed RXD. The firmware must drive
  UART1 TX low or tri-state it and keep UART_SEL low while +3V3_GNSS is off. The 100 kohm
  pull-down on GNSS_CLK10 (measure sheet) only sinks.
- The heatsink (mandatory, HD 5.5) is a mechanical item for the board, not on this sheet.
- The TP helper in `common.py` adds test pads without sourcing fields; they are copper
  only, not BOM parts.

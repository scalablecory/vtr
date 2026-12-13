"""Sheet "gnss": the Quectel LC99T(IA) receiver, its RF front end and antenna supply, and
the UART switch that gives the Pi a transparent path to the receiver.

Calculations, part choices and what is unverified: `notes_gnss.md`.
"""

from __future__ import annotations

import symbols as symlib
from symbols import BIDI, IN, NC as NCT, OC, OUT, PAS, PIN, POUT, Pin

from design.bom_gnss_measure import c, c_nm, flag_supplies, l, r
from design.common import NC, TP, footprint, kicad_symbol, own_footprint

HD = "https://quectel.com/content/uploads/2024/04/Quectel_LC99TIA_Hardware_Design_V1.0.pdf"

# Quectel LC99T(IA) Hardware Design V1.0 (2024-01-25), HD above: Figure 2 "Pin Assignment"
# and Table 6 "Pin Description". 28 LCC pins, no exposed pad. RESERVED pins (1, 2, 5, 9, 19,
# 24 to 27) "must be left N/C and cannot be connected to power or GND".
LC99T = symlib.SymbolSpec(
    "LC99T",
    reference="U",
    description="Quectel LC99T(IA) dual-band (L1 + L5) timing GNSS module, LCC-28",
    datasheet=HD,
    pins=[
        Pin("6", "VCC", PIN, "L"),
        Pin("11", "V_BCKP", PIN, "L"),
        Pin("10", "RESET_N", IN, "L"),
        Pin("12", "BOOT", BIDI, "L"),
        Pin("3", "TXD", OUT, "L"),
        Pin("4", "RXD", IN, "L"),
        Pin("8", "VCC_OUT", POUT, "L"),
        Pin("7", "GND", PIN, "B"),
        Pin("13", "GND", PIN, "B"),
        Pin("14", "GND", PIN, "B"),
        Pin("15", "GND", PIN, "B"),
        Pin("17", "GND", PIN, "B"),
        Pin("16", "RF_IN", PAS, "R"),
        Pin("18", "VDD_RF", POUT, "R"),
        Pin("20", "ANT_DET", IN, "R"),
        Pin("21", "ANT_ON", OUT, "R"),
        Pin("22", "ANT_SHORT", IN, "R"),
        Pin("23", "CLK_OUT", OUT, "R"),
        Pin("28", "1PPS", OUT, "R"),
        Pin("1", "RESERVED", NCT, "T"),
        Pin("2", "RESERVED", NCT, "T"),
        Pin("5", "RESERVED", NCT, "T"),
        Pin("9", "RESERVED", NCT, "T"),
        Pin("19", "RESERVED", NCT, "T"),
        Pin("24", "RESERVED", NCT, "T"),
        Pin("25", "RESERVED", NCT, "T"),
        Pin("26", "RESERVED", NCT, "T"),
        Pin("27", "RESERVED", NCT, "T"),
    ],
)

# RF360 (Qualcomm) B2651, ordering code B39162B2651P810, data sheet v2.0 (2021-03-18),
# https://atta.szlcsc.com/upload/public/pdf/source/20250421/D622D03FB3427FE6EBA1A7F7A2E568BB.pdf
# section 4 "Pin configuration": 2 input, 5 output, 1, 3, 4, 6 ground. A comb filter with two
# pass bands, 1166-1254 MHz (L5/E5a/B2a, and L2) and 1545-1610 MHz (L1/E1/B1C/G1), so it
# covers both bands the LC99T tracks.
B2651 = symlib.SymbolSpec(
    "B39162B2651P810",
    reference="FL",
    description="SAW comb filter, GNSS L1 + L2/L5, 1.5 x 1.1 mm (RF360 B2651)",
    datasheet="https://atta.szlcsc.com/upload/public/pdf/source/20250421/D622D03FB3427FE6EBA1A7F7A2E568BB.pdf",
    pins=[
        Pin("2", "IN", PAS, "L"),
        Pin("5", "OUT", PAS, "R"),
        Pin("1", "GND", PAS, "B"),
        Pin("3", "GND", PAS, "B"),
        Pin("4", "GND", PAS, "B"),
        Pin("6", "GND", PAS, "B"),
    ],
)

# TI TPS2553, SLVS841G (revised October 2026), https://www.ti.com/lit/ds/symlink/tps2553.pdf,
# Table 5-1 "Pin Functions", SOT-23 (DBV) column: 1 IN, 2 GND, 3 EN (active high),
# 4 FAULT (open drain, active low), 5 ILIM, 6 OUT.
TPS2553 = symlib.SymbolSpec(
    "TPS2553DBV",
    reference="U",
    description="TI TPS2553 adjustable current-limited load switch, active-high EN, SOT-23-6",
    datasheet="https://www.ti.com/lit/ds/symlink/tps2553.pdf",
    pins=[
        Pin("1", "IN", PIN, "L"),
        Pin("3", "EN", IN, "L"),
        Pin("5", "ILIM", PAS, "L"),
        Pin("6", "OUT", POUT, "R"),
        Pin("4", "~{FAULT}", OC, "R"),
        Pin("2", "GND", PIN, "B"),
    ],
)


def build(d):
    s = d.sheet("gnss", "GNSS receiver")
    flag_supplies(s, ["GND", "+3V3", "+3V3_GNSS"])

    # --- The module ---------------------------------------------------------------------
    d.drawn_symbol(LC99T)
    u = s.part("U", "LC99T", own_footprint("Quectel_LC99T_LCC-28_17.0x22.4mm"), "LC99T(IA)",
               Manufacturer="Quectel", MPN="LC99TIA", LCSC="-", Datasheet=HD,
               Note="Heatsink with TIM on the shield is mandatory (HD 5.5)")
    u["VCC"] = "+3V3_GNSS"
    u["V_BCKP"] = "GNSS_VBCKP"
    u["RESET_N"] = "GNSS_RESET_N"
    u["BOOT"] = "GNSS_BOOT_PIN"
    u["TXD"] = "MCU_U1_RX"          # the module's TXD always reaches the MCU's UART1 RX
    u["RXD"] = "GNSS_RXD"
    u["GND"] = "GND"
    u["RF_IN"] = "GNSS_RF_IN"
    u["CLK_OUT"] = "GNSS_CLKOUT_PIN"
    u["1PPS"] = "GNSS_PPS_PIN"
    # VCC_OUT and VDD_RF: the antenna is powered from the TPS2553 below, not from the module.
    # ANT_DET, ANT_SHORT, ANT_ON: detection is done by the TPS2553 FAULT and the shunt ADC
    # inputs; HD Table 6 says "If unused, leave the pin N/C" for each.
    for p in ("VCC_OUT", "VDD_RF", "ANT_DET", "ANT_SHORT", "ANT_ON", "RESERVED"):
        u[p] = NC

    # VCC: HD 3.2.1 Figure 4, a TVS plus 10 uF, 100 nF and 33 pF (33 pF closest to the pin).
    _tvs(s, "+3V3_GNSS")
    c(s, "10u", "+3V3_GNSS", "GND")
    c(s, "100n", "+3V3_GNSS", "GND")
    c(s, "33p", "+3V3_GNSS", "GND")

    # V_BCKP: from the always-on +3V3 through a Schottky diode (HD 3.2.2: 2.1 to 3.6 V, 280 uA
    # running, 55 uA in backup). BAT54WS: VF 240 mV at 0.1 mA, 320 mV at 1 mA (Diodes DS30098
    # Rev. 14, Electrical Characteristics), so V_BCKP is about 3.0 V, inside the range at
    # +3V3's -3 % corner too (3.2 - 0.32 = 2.88 V). Figure 5: TVS, 4.7 uF, 100 nF, 33 pF.
    kicad_symbol(d, "Device", "D_Schottky")
    dd = s.part("D", "D_Schottky", footprint("Diode_SMD", "D_SOD-323"), "BAT54WS",
                Manufacturer="Diodes Incorporated", MPN="BAT54WS-7-F", LCSC="C124205",
                Datasheet="https://www.diodes.com/assets/Datasheets/ds30098.pdf")
    dd["A"] = "+3V3"
    dd["K"] = "GNSS_VBCKP"
    s.pwr_flag("GNSS_VBCKP")     # fed through the diode (passive): a supply for ERC
    _tvs(s, "GNSS_VBCKP")
    c(s, "4.7u", "GNSS_VBCKP", "GND")
    c(s, "100n", "GNSS_VBCKP", "GND")
    c(s, "33p", "GNSS_VBCKP", "GND")

    # RESET_N: HD 4.2.1, internal 10 kohm pull-up to V_BCKP, "no external pull-up circuit is
    # allowed"; an open-drain driver (Figure 11), low for at least 100 ms. GNSS_RESET high
    # resets; the pull-down keeps the module running while the MCU is in reset.
    kicad_symbol(d, "Transistor_FET", "2N7002")
    q = s.part("Q", "2N7002", footprint("Package_TO_SOT_SMD", "SOT-23"), "2N7002",
               Manufacturer="onsemi", MPN="2N7002LT1G", LCSC="C16338",
               Datasheet="https://www.onsemi.com/download/data-sheet/pdf/2n7002l-d.pdf")
    q["G"] = "GNSS_RESET"
    q["S"] = "GND"
    q["D"] = "GNSS_RESET_N"
    r(s, "100k", "GNSS_RESET", "GND")

    # BOOT: HD 4.2.2, internal pull-down; the module drives the pin itself in normal operation
    # (Figure 13), so the MCU reaches it only through 1 kohm and drives it high only to enter
    # download mode (high for about 50 ms from power-up, Figure 14).
    r(s, "1k", "GNSS_BOOT", "GNSS_BOOT_PIN")

    # Outputs. CLK_OUT (10 MHz) and 1PPS leave through 33 ohm series terminations at the pin
    # (the module's CMOS driver plus 33 ohm is about the 50 ohm trace impedance).
    r(s, "33", "GNSS_CLKOUT_PIN", "GNSS_CLK10")
    r(s, "33", "GNSS_PPS_PIN", "GNSS_PPS")

    # Test pads on TXD, RXD, BOOT and RESET_N.
    for n in ("MCU_U1_RX", "GNSS_RXD", "GNSS_BOOT_PIN", "GNSS_RESET_N"):
        TP(s, n)

    _rf(s, d)
    _antenna_supply(s, d)
    _uart(s, d)


def _tvs(s, net):
    # onsemi ESD5Z3.3T1G, ESD5Z2.5T1/D Rev. 10: VRWM 3.3 V, SOD-523, pin 1 cathode.
    kicad_symbol(s.design, "Diode", "ESD5Zxx")
    t = s.part("D", "ESD5Zxx", footprint("Diode_SMD", "D_SOD-523"), "ESD5Z3.3T1G",
               Manufacturer="onsemi", MPN="ESD5Z3.3T1G", LCSC="C61148",
               Datasheet="https://www.onsemi.com/pdf/datasheet/esd5z2.5t1-d.pdf")
    t["K"] = net
    t["A"] = "GND"


def _rf(s, d):
    """HD 5.2.1 Figure 16 in order from the connector: ESD diode (at most 0.6 pF), the bias
    feed (L1 at least 68 nH with C4 100 pF and C5 100 nF at its cold end), C1 100 pF DC
    block, the pi matching network (R1 0 ohm, C2 and C3 not mounted), then the SAW filter
    circuit next to RF_IN."""
    # Edge-launch SMA for a 1.6 mm board (Amphenol RF 132289; KiCad's footprint).
    kicad_symbol(d, "Connector", "Conn_Coaxial")
    j = s.part("J", "Conn_Coaxial", footprint("Connector_Coaxial", "SMA_Amphenol_132289_EdgeMount"),
               "SMA antenna", Manufacturer="Amphenol RF", MPN="132289", LCSC="C3172723",
               Datasheet="https://www.amphenolrf.com/library/download/link/link_id/595984/parent/132289/")
    j["In"] = "GNSS_ANT"
    j["Ext"] = "GND"

    # ESD: Leiditech ESD101-B1-02EL, CJ 0.22 pF typ, VRWM 5 V, bidirectional, DFN1006-2
    # (= SOD-882); data sheet Rev 03.07.2021, Electrical Characteristics.
    kicad_symbol(d, "Device", "D_TVS")
    e = s.part("D", "D_TVS", footprint("Diode_SMD", "D_SOD-882"), "ESD101-B1-02EL",
               Manufacturer="Leiditech", MPN="ESD101-B1-02EL", LCSC="C5139332",
               Datasheet="https://wmsc.lcsc.com/wmsc/upload/file/pdf/v2/lcsc/2208161803_Leiditech-ESD101-B1-02EL_C5139332.pdf")
    e["A1"] = "GNSS_ANT"
    e["A2"] = "GND"

    # Bias-T: choke from the antenna line to the DC feed (ANT_SHUNT_LO, the cold end of the
    # current shunt), C4 100 pF and C5 100 nF there.
    l(s, "68n", "GNSS_ANT", "ANT_SHUNT_LO")
    c(s, "100p", "ANT_SHUNT_LO", "GND")
    c(s, "100n", "ANT_SHUNT_LO", "GND")

    # C1 DC block, then the pi network (R1 0 ohm, C2 and C3 footprints, not mounted).
    c(s, "100p", "GNSS_ANT", "GNSS_RF_A")
    c_nm(s, "GNSS_RF_A", "GND")
    r(s, "0", "GNSS_RF_A", "GNSS_RF_B")
    c_nm(s, "GNSS_RF_B", "GND")

    # SAW filter circuit (B2651 data sheet section 5, "Matching circuit"): Lp2 3.9 nH shunt at
    # the input, Lp5 5.3 nH (5.1 nH fitted) shunt at the output.
    d.drawn_symbol(B2651)
    f = s.part("FL", "B39162B2651P810", own_footprint("RF360_B2651_1.5x1.1mm"), "B39162B2651P810",
               Manufacturer="RF360 (Qualcomm)", MPN="B39162B2651P810", LCSC="C22390703",
               Datasheet=B2651.datasheet)
    f["IN"] = "GNSS_RF_B"
    f["OUT"] = "GNSS_RF_C"
    f["GND"] = "GND"
    l(s, "3.9n", "GNSS_RF_B", "GND")
    l(s, "5.1n", "GNSS_RF_C", "GND")
    # The output shunt inductor is a DC short to ground; HD does not say whether RF_IN is
    # DC-blocked inside the module, so a second 100 pF C0G block (about 1 ohm at 1.2 GHz)
    # keeps the inductor off any bias the module puts on RF_IN.
    c(s, "100p", "GNSS_RF_C", "GNSS_RF_IN")


def _antenna_supply(s, d):
    """+3V3_GNSS -> TPS2553 (limit about 130 mA) -> 10 ohm shunt -> the bias-T choke."""
    d.drawn_symbol(TPS2553)
    u = s.part("U", "TPS2553DBV", footprint("Package_TO_SOT_SMD", "SOT-23-6"), "TPS2553",
               Manufacturer="Texas Instruments", MPN="TPS2553DBVR", LCSC="C55266",
               Datasheet=TPS2553.datasheet)
    u["IN"] = "+3V3_GNSS"
    u["GND"] = "GND"
    u["EN"] = "ANT_EN"
    u["~{FAULT}"] = "ANT_FAULT_N"
    u["OUT"] = "ANT_SHUNT_HI"
    # Current limit, SLVS841G equations (2) and (1), (3) (R in kohm, I in mA):
    #   IOS_nom = 23950 / R^0.977, IOS_max = 22980 / R^0.94, IOS_min = 25230 / R^1.016.
    # 130 mA nominal: R = (23950 / 130)^(1 / 0.977) = 208 kohm -> 210 kohm (E96), giving
    # 129 mA nominal, 110 mA min, 151 mA max (the table's 110 / 130 / 150 mA at 210 kohm).
    r(s, "210k", "ANT_ILIM", "GND")
    u["ILIM"] = "ANT_ILIM"
    c(s, "100n", "+3V3_GNSS", "GND")       # IN: 0.1 uF or more at the pin (Table 5-1)
    c(s, "1u", "ANT_SHUNT_HI", "GND")      # OUT
    r(s, "10k", "ANT_FAULT_N", "+3V3")     # FAULT is open drain; pull-up to +3V3 (interfaces)
    r(s, "100k", "ANT_EN", "GND")          # antenna off until the firmware enables it

    # 10 ohm shunt, 1206 (0.25 W): 150 mA into a short dissipates 0.225 W.
    r(s, "10", "ANT_SHUNT_HI", "ANT_SHUNT_LO", size="1206")

    # Both ends to the MCU's ADC through 2:1 dividers with 100 nF (5 kohm source, tau 0.5 ms):
    # the shunt sits at up to 3.3 V, the ADC's full scale is its 3.3 V reference.
    for end, adc in (("ANT_SHUNT_HI", "ANT_ISENSE_HI"), ("ANT_SHUNT_LO", "ANT_ISENSE_LO")):
        r(s, "10k", end, adc)
        r(s, "10k", adc, "GND")
        c(s, "100n", adc, "GND")


def _uart(s, d):
    """TS5A23157 dual SPDT on +3V3, both selects on UART_SEL (pull-down).
    SCDS165F Table 1: IN low connects NC to COM, IN high connects NO to COM.
      switch 1: COM1 = PI_TXD_H, NC1 = MCU_U0_RX, NO1 = GNSS_RXD
      switch 2: COM2 = PI_RXD_H, NC2 = MCU_U0_TX, NO2 = MCU_U1_RX (the module's TXD)
    """
    # KiCad's Analog_Switch:TS5A23157DGS matches SCDS165F "Pin Functions" (1 IN1, 2 NO1,
    # 3 GND, 4 NO2, 5 IN2, 6 COM2, 7 NC2, 8 V+, 9 NC1, 10 COM1); its pins carry no names,
    # so they are set by number.
    kicad_symbol(d, "Analog_Switch", "TS5A23157DGS")
    u = s.part("U", "TS5A23157DGS", footprint("Package_SO", "TSSOP-10_3x3mm_P0.5mm"), "TS5A23157",
               Manufacturer="Texas Instruments", MPN="TS5A23157DGSR", LCSC="C11133",
               Datasheet="https://www.ti.com/lit/ds/symlink/ts5a23157.pdf")
    u.connect(**{"_1": "UART_SEL", "_5": "UART_SEL",
                 "_10": "PI_TXD_H", "_9": "MCU_U0_RX", "_2": "GNSS_RXD",
                 "_6": "PI_RXD_H", "_7": "MCU_U0_TX", "_4": "MCU_U1_RX",
                 "_3": "GND", "_8": "+3V3"})
    c(s, "100n", "+3V3", "GND")
    r(s, "100k", "UART_SEL", "GND")
    # MCU UART1 TX reaches the module's RXD through 1 kohm, so the Pi's TX (through the
    # switch) wins when the switch is set to the receiver.
    r(s, "1k", "MCU_U1_TX", "GNSS_RXD")

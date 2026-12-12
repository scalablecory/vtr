"""Sheet `synth`: the Si5340 ensemble synthesizer, the ensemble PPS retime flip-flop,
the four SMA output drivers (two 10 MHz sine through 7th-order low-pass filters, two
PPS at 5 V) and the two glitch-free header 10 MHz gates.

Calculations, part choices and open items: `design/notes_synth.md`.
"""

from __future__ import annotations

from symbols import IN, OUT, BIDI, PIN, NC as NCT, Pin, SymbolSpec

from design.common import L, NC, TP, footprint, kicad_symbol
from design.sheet_ocxo import (PASSIVES, TI, bypass, c, lcsc, lvc125, lvc74, r, supply_flags,
                               ti)

SI5340_DS = ("https://www.skyworksinc.com/-/media/Skyworks/SL/documents/public/data-sheets/"
             "si5341-40-d-datasheet.pdf")
SI5340_RM = ("https://www.skyworksinc.com/-/media/Skyworks/SL/documents/public/"
             "reference-manuals/si5341-40-d-rm.pdf")


def _si5340_symbol(d):
    # Si5341/40 Rev D data sheet, Rev. 1.1 (30 Nov 2021), Table 9.1 Pin Descriptions,
    # Si5340 column (44-QFN 7x7): 1 IN1, 2 IN1b, 3 IN_SEL0, 4 X1, 5 XA, 6 XB, 7 X2,
    # 8 VDDA, 9 VDDA, 10 IN2, 11 IN2b, 12 OEb, 13 SDA/SDIO, 14 SCLK, 15 A1/SDO,
    # 16 A0/CSb, 17 RSTb, 18 VDDO0, 19 OUT0b, 20 OUT0, 21 VDD, 22 NC, 23 VDDO1,
    # 24 OUT1b, 25 OUT1, 26 VDDS, 27 LOLb, 28 LOS_XAXBb, 29 VDDO2, 30 OUT2b, 31 OUT2,
    # 32 VDD, 33 INTRb, 34 VDDO3, 35 OUT3b, 36 OUT3, 37 IN_SEL1, 38 I2C_SEL, 39 VDD,
    # 40 VDD, 41 FB_IN, 42 FB_INb, 43 IN0, 44 IN0b; GND PAD = KiCad's pad 45.
    L_, R_, T_, B_ = "L", "R", "T", "B"
    pins = [
        Pin("43", "IN0", IN, L_), Pin("44", "IN0b", IN, L_),
        Pin("1", "IN1", IN, L_), Pin("2", "IN1b", IN, L_),
        Pin("10", "IN2", IN, L_), Pin("11", "IN2b", IN, L_),
        Pin("41", "FB_IN", IN, L_), Pin("42", "FB_INb", IN, L_),
        Pin("5", "XA", IN, L_), Pin("6", "XB", IN, L_), Pin("4", "X1", IN, L_), Pin("7", "X2", IN, L_),
        Pin("3", "IN_SEL0", IN, L_), Pin("37", "IN_SEL1", IN, L_),
        Pin("38", "I2C_SEL", IN, L_), Pin("13", "SDA/SDIO", BIDI, L_), Pin("14", "SCLK", IN, L_),
        # A1/SDO is I/O in the table; in I2C mode it is the A1 input.
        Pin("15", "A1/SDO", IN, L_), Pin("16", "A0/~{CSb}", IN, L_),
        Pin("17", "~{RSTb}", IN, L_), Pin("12", "~{OEb}", IN, L_),
        Pin("20", "OUT0", OUT, R_), Pin("19", "OUT0b", OUT, R_),
        Pin("25", "OUT1", OUT, R_), Pin("24", "OUT1b", OUT, R_),
        Pin("31", "OUT2", OUT, R_), Pin("30", "OUT2b", OUT, R_),
        Pin("36", "OUT3", OUT, R_), Pin("35", "OUT3b", OUT, R_),
        Pin("33", "~{INTRb}", OUT, R_), Pin("27", "~{LOLb}", OUT, R_), Pin("28", "~{LOS_XAXBb}", OUT, R_),
        Pin("22", "NC", NCT, R_),
        Pin("21", "VDD", PIN, T_), Pin("32", "VDD", PIN, T_), Pin("39", "VDD", PIN, T_),
        Pin("40", "VDD", PIN, T_), Pin("8", "VDDA", PIN, T_), Pin("9", "VDDA", PIN, T_),
        Pin("18", "VDDO0", PIN, T_), Pin("23", "VDDO1", PIN, T_), Pin("29", "VDDO2", PIN, T_),
        Pin("34", "VDDO3", PIN, T_), Pin("26", "VDDS", PIN, T_),
        Pin("45", "GND_PAD", PIN, B_),
    ]
    return d.drawn_symbol(SymbolSpec("Si5340B-D-GM", pins, datasheet=SI5340_DS,
                                     description="4-output any-frequency clock generator, 44-QFN"))


def _lmk1c1102_symbol(d):
    # LMK1C1102, SNAS791D (rev. Feb 2022), Figure 6-1 (PW, TSSOP-8) and Table 6-1:
    # 1 CLKIN, 2 1G, 3 Y0, 4 GND, 5 NC, 6 VDD, 7 NC, 8 Y1.
    pins = [Pin("1", "CLKIN", IN, "L"), Pin("2", "1G", IN, "L"), Pin("6", "VDD", PIN, "T"),
            Pin("4", "GND", PIN, "B"), Pin("3", "Y0", OUT, "R"), Pin("8", "Y1", OUT, "R"),
            Pin("5", "NC", NCT, "R"), Pin("7", "NC", NCT, "R")]
    return d.drawn_symbol(SymbolSpec("LMK1C1102", pins, datasheet=ti("lmk1c1102"),
                                     description="1:2 LVCMOS clock buffer, synchronous output enable"))


def _ind(s, value, a, b, size):
    maker, mpn, code = PASSIVES[("L", size, value)]
    metric = {"0603": "1608", "0805": "2012"}[size]
    return L(s, value, a, b, footprint_id=footprint("Inductor_SMD", f"L_{size}_{metric}Metric"),
             Manufacturer=maker, MPN=mpn, LCSC=code, Datasheet=lcsc(code), Size=size)


SMA_DS = "https://www.amphenolrf.com/library/download/link/link_id/595984/parent/132289/"
TVS_DS = ti("tpd1e10b06")


def _sma(s, net, name):
    # Amphenol RF 132289 edge-mount SMA jack, the board's one SMA part (the `gnss`
    # antenna jack uses it too). KiCad's footprint SMA_Amphenol_132289_EdgeMount is drawn
    # from the drawing above: pad 1 the centre pin, the four pads 2 the body. KiCad's
    # Conn_Coaxial: 1 In, 2 Ext.
    sym = kicad_symbol(s.design, "Connector", "Conn_Coaxial")
    j = s.part("J", sym, footprint("Connector_Coaxial", "SMA_Amphenol_132289_EdgeMount"),
               name, Manufacturer="Amphenol RF", MPN="132289", LCSC="C3172723", Datasheet=SMA_DS)
    j.connect(**{"1": net, "2": "GND"})
    return j


def _esd(s, net):
    # TPD1E10B06 SLLSEB1G (rev. Aug 2024), Table 4-1 Pin Functions: pins 1 and 2 are
    # both "ESD protected I/O, connect the other pin to ground" (bidirectional, 5.5 V
    # VRWM either way, CIO 12 pF typ, 5.6 Electrical Characteristics). DYA = SOT-5X3,
    # TI's drawing DYA0002A "SOT (SOD-523)": KiCad's D_SOD-523 (pads 1, 2). KiCad's
    # Device:D_TVS (bidirectional): 1 A1, 2 A2. Bidirectional because the 10 MHz sine
    # swings to -1 V; the same part on the PPS outputs keeps one part on the board.
    sym = kicad_symbol(s.design, "Device", "D_TVS")
    dz = s.part("D", sym, footprint("Diode_SMD", "D_SOD-523"), "TPD1E10B06", Manufacturer=TI,
                MPN="TPD1E10B06DYAR", LCSC="C3712135", Datasheet=TVS_DS)
    dz.connect(**{"1": net, "2": "GND"})
    return dz


def lvc1t45(s, a, b, *, vcca="+3V3_CLK", vccb="+5V_SYS"):
    """A 3.3 V to 5 V buffer: A in (thresholds on VCCA), B out at VCCB; DIR high = A to B."""
    # SN74LVC1T45 SCES515N (rev. Jun 2024), Table 4-1 Pin Functions, DBV (SOT-23-6):
    # 1 VCCA, 2 GND, 3 A, 4 B, 5 DIR, 6 VCCB. KiCad's SN74LVC1T45DBV matches.
    sym = kicad_symbol(s.design, "Logic_LevelTranslator", "SN74LVC1T45DBV")
    u = s.part("U", sym, footprint("Package_TO_SOT_SMD", "SOT-23-6"), "SN74LVC1T45",
               Manufacturer=TI, MPN="SN74LVC1T45DBVR", LCSC="C7843", Datasheet=ti("sn74lvc1t45"))
    u.connect(**{"1": vcca, "2": "GND", "3": a, "4": b, "5": vcca, "6": vccb})
    bypass(s, vcca)
    bypass(s, vccb)
    return u


def sine_output(s, src, tag, name):
    """Three SN74LVC1G125 in parallel, 140 ohm each (50 ohm source with their ~10 to
    15 ohm output resistance), AC coupled into a 7th-order 50 ohm Butterworth
    low-pass (fc 14 MHz) and an edge SMA: about +10 dBm sine at 10 MHz."""
    node = f"{tag}_SUM"
    for i in range(3):
        y = f"{tag}_DRV{i}"
        lvc125(s, src, y)
        r(s, "140", y, node)
    c(s, "100n", node, f"{tag}_F0")                      # DC block (0.16 ohm at 10 MHz)
    c(s, "100p", f"{tag}_F0", "GND")                     # C1  101 pF ideal
    _ind(s, "680n", f"{tag}_F0", f"{tag}_F1", "0805")    # L2  709 nH
    c(s, "390p", f"{tag}_F1", "GND")                     # C3  410 pF
    _ind(s, "1.2u", f"{tag}_F1", f"{tag}_F2", "0603")    # L4  1137 nH
    c(s, "390p", f"{tag}_F2", "GND")                     # C5  410 pF
    _ind(s, "680n", f"{tag}_F2", f"{tag}_RF", "0805")    # L6  709 nH
    c(s, "91p", f"{tag}_RF", "GND")                      # C7  101 pF = 91p + 12 pF ESD
    _esd(s, f"{tag}_RF")
    _sma(s, f"{tag}_RF", name)


def pps_output(s, src, tag, name):
    """Four SN74LVC1T45 (A at 3.3 V, B at 5 V), 180 ohm each: with their <= 22 ohm
    output resistance a ~50 ohm source; about 2.5 V into 50 ohm (12 mA per gate,
    recommended limit 32 mA) and 5 V into a high impedance."""
    node = f"{tag}_RF"
    for i in range(4):
        y = f"{tag}_DRV{i}"
        lvc1t45(s, src, y)
        r(s, "180", y, node)
    _esd(s, node)
    _sma(s, node, name)


def build(d):
    s = d.sheet("synth", "Ensemble synthesizer and outputs")
    supply_flags(s, ["GND", "+3V3_CLK", "+1V8_SYN", "+5V_SYS"])

    # ---- Si5340 -----------------------------------------------------------------------
    # Grade B: 0.0001 to 350 MHz, integer and fractional MultiSynths (data sheet
    # section 2, Ordering Guide); fractional dividers are what the DCO steps need.
    # Footprint: KiCad's QFN-44 7x7 EP5.2 with thermal vias (27 vias; RM 12.3 asks for
    # 25 or more). Land pattern per data sheet Table 11.1: pads 0.30 x 0.85, C1 6.90,
    # EP 5.30; KiCad's pads are 0.25 x 1.075 (same outer edge, 3.875), EP 5.2: within the
    # package's lead and pad tolerances.
    u = s.part("U", _si5340_symbol(d),
               footprint("Package_DFN_QFN", "QFN-44-1EP_7x7mm_P0.5mm_EP5.2x5.2mm_ThermalVias"),
               "Si5340B-D-GM", Manufacturer="Skyworks", MPN="SI5340B-D-GM", LCSC="C3607873",
               Datasheet=SI5340_DS)
    # Supplies (RM 12.2: a 0402 1.0 uF per supply pin; an optional 0603 0 ohm in series
    # with each supply, a ferrite later if needed).
    r(s, "0", "+1V8_SYN", "SYN_VDD", size="0603")
    r(s, "0", "+3V3_CLK", "SYN_VDDA", size="0603")
    r(s, "0", "+3V3_CLK", "SYN_VDDO", size="0603")
    for n in ("SYN_VDD", "SYN_VDDA", "SYN_VDDO"):
        s.pwr_flag(n)           # local rails fed through the 0 ohm links
    for p in ("21", "32", "39", "40"):
        u[p] = "SYN_VDD"
        c(s, "1u", "SYN_VDD", "GND")
    for p in ("8", "9"):
        u[p] = "SYN_VDDA"
        c(s, "1u", "SYN_VDDA", "GND")
    for p in ("18", "23", "29", "34"):
        u[p] = "SYN_VDDO"
        c(s, "1u", "SYN_VDDO", "GND")
    u["26"] = "+3V3_CLK"            # VDDS: LOLb/LOS levels at 3.3 V; 0.1 to 1 uF
    c(s, "1u", "+3V3_CLK", "GND")
    c(s, "10u", "SYN_VDDA", "GND", size="0805")
    c(s, "10u", "SYN_VDD", "GND", size="0805")
    u["45"] = "GND"

    # IN0, single-ended LVCMOS 3.3 V (RM Figure 4.2 "Standard AC-Coupled Single-Ended"):
    # RS is the fan-out's 15 ohm on `ocxo`; R1 267 / R2 845 ohm keep INx below
    # 3.6 Vpp (E24 here: 270 / 820 ohm, 2.4 Vpp at the pin); C1 6 pF across R1 for the
    # slew rate; R2 AC-grounded by 0.1 uF; 0.1 uF into IN0 (1.6 ohm at 10 MHz, < 20);
    # IN0b AC-coupled to ground by 0.1 uF.
    r(s, "270", "SYN_REFIN", "SYN_IN0_ATT")
    c(s, "6p", "SYN_REFIN", "SYN_IN0_ATT")
    r(s, "820", "SYN_IN0_ATT", "SYN_IN0_R2")
    c(s, "100n", "SYN_IN0_R2", "GND")
    c(s, "100n", "SYN_IN0_ATT", "SYN_IN0")
    c(s, "100n", "SYN_IN0B", "GND")
    u["43"], u["44"] = "SYN_IN0", "SYN_IN0B"
    # Unused inputs, powered down by register: left floating (data sheet Table 9.1;
    # RM 4.2, 4.3). XA/XB unused with an input clock as the reference: floating; X1/X2
    # disconnected (Table 9.1). IN_SEL pins unused (register-selected input): floating
    # with their internal pull-ups. NC pin 22 not connected.
    for p in ("1", "2", "10", "11", "41", "42", "5", "6", "4", "7", "3", "37", "22"):
        u[p] = NC
    # Serial interface: I2C (I2C_SEL high, tied to 3.3 V: within its 3.8 V rating, and
    # high in both IO_VDD_SEL modes). Address 1110 1 A1 A0 = 0x74 with A1 = A0 = 0
    # (RM 8.1, Figure 8.3). Pull-ups on `mcu`. The firmware writes IO_VDD_SEL
    # (0x0943[0]) = 1 (VDDA, 3.3 V) first.
    u["38"] = "+3V3_CLK"
    u["13"], u["14"] = "I2C_SDA", "I2C_SCL"
    u["15"], u["16"] = "GND", "GND"
    # Control. RSTb: internal ~20 k pull-up, MCU-driven. OEb: internal ~20 k pull-down,
    # so its pull-up must beat that and the RP2350's reset pull-down (36 to 113 k):
    # 2.2 k gives 3.3 V x 12.9k / 15.1k = 2.8 V > 0.7 x 3.3 V = 2.31 V (outputs off at
    # reset). INTRb: push-pull.
    u["17"] = "SYN_RST_N"
    u["12"] = "SYN_OE_N"
    r(s, "2.2k", "+3V3_CLK", "SYN_OE_N")
    u["33"] = "SYN_INT_N"
    u["27"], u["28"] = "TP_SYN_LOL_N", "TP_SYN_LOS_N"
    TP(s, "TP_SYN_LOL_N")
    TP(s, "TP_SYN_LOS_N")

    # Outputs, LVCMOS 3.3 V, OUTx_CMOS_DRV = 3 (22 ohm, RM 5.3.5 Table): 27 ohm series
    # makes ~50 ohm. The complementary OUTxb pins are left unconnected.
    for p, raw, net in (("20", "SYN_OUT0", "ENS_10M"), ("25", "SYN_OUT1", "ENS_PPS_CLK"),
                        ("31", "SYN_OUT2", "ENS_10M_RB"), ("36", "SYN_OUT3", "TP_SYN_OUT3")):
        u[p] = raw
        r(s, "27", raw, net)
    for p in ("19", "24", "30", "35"):
        u[p] = NC
    TP(s, "TP_SYN_OUT3")

    # ---- Ensemble PPS: PIO pulse retimed on OUT1 ----------------------------------------
    lvc74(s, "ENS_PPS_CLK", "ENS_PPS_PIO", "ENS_PPS")

    # ---- SMA outputs ------------------------------------------------------------------
    sine_output(s, "OCXO_10M_DRV", "OCXO10M", "SMA OCXO 10 MHz")
    sine_output(s, "ENS_10M", "ENS10M", "SMA ENS 10 MHz")
    pps_output(s, "GNSS_PPS", "GNSSPPS", "SMA GNSS PPS")
    pps_output(s, "ENS_PPS", "ENSPPS", "SMA ENS PPS")

    # ---- Header 10 MHz gates: LMK1C1102, synchronous (glitch-free) 1G ------------------
    # 1G has a 300 k internal pull-down; 10 k to GND adds the board's own (off by
    # default; the RP2350 pull-down is also low). Y0 through 15 ohm (Rout 50 ohm typ);
    # Y1 unused, left floating (SNAS791D 9.3).
    for src, en, out in (("OCXO_10M_HDR", "HDR_OCXO10M_EN", "OCXO_10M_GATED"),
                         ("ENS_10M", "HDR_ENS10M_EN", "ENS_10M_GATED")):
        sym = _lmk1c1102_symbol(d) if "LMK1C1102" not in d._symbols else "LMK1C1102"
        g = s.part("U", sym, footprint("Package_SO", "TSSOP-8_4.4x3mm_P0.65mm"), "LMK1C1102",
                   Manufacturer=TI, MPN="LMK1C1102PWR", LCSC="C2859546", Datasheet=ti("lmk1c1102"))
        raw = f"{out}_Y0"
        g.connect(**{"1": src, "2": en, "3": raw, "4": "GND", "5": NC, "6": "+3V3_CLK",
                     "7": NC, "8": NC})
        r(s, "10k", en, "GND")
        r(s, "15", raw, out)
        bypass(s, "+3V3_CLK")

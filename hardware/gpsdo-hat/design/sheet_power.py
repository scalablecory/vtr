"""Sheet "power": USB-C, ESD, the TPS2121 power mux and every rail of design/interfaces.md.

The current budget and every calculation behind the values here: notes_power.md.
"""

from __future__ import annotations

import symbols as symlib
from design.common import NC, footprint, kicad_symbol
from design.parts_power import C, R, decouple

P = symlib.Pin
IN, OUT, BIDI, PAS, PIN, POUT, OC, NCT = (symlib.IN, symlib.OUT, symlib.BIDI, symlib.PAS, symlib.PIN,
                                          symlib.POUT, symlib.OC, symlib.NC)
# A drawn symbol's second OUT pin is passive: two power outputs on one net are an ERC error.

TI = "Texas Instruments"


def _usb(s, d):
    # GCT USB4105-GF-A, USB 2.0 Type-C receptacle, 16 positions, top mount.
    # Source: https://gct.co/files/drawings/usb4105.pdf (drawing, revision of 4 October; contact
    # table "A1 GND ... B12 GND"; shell stake length blank = 0.95 mm). KiCad's
    # USB_C_Receptacle_USB2.0_16P has pins A1 A4 A5 A6 A7 A8 A9 A12 B1 B4 B5 B6 B7 B8 B9 B12 SH;
    # the footprint USB_C_Receptacle_GCT_USB4105-xx-A_16P_TopMnt_Horizontal (made from the same
    # drawing) has the same pad names, SH for the four shell stakes.
    sym = kicad_symbol(d, "Connector", "USB_C_Receptacle_USB2.0_16P")
    j = s.part("J", sym, footprint("Connector_USB", "USB_C_Receptacle_GCT_USB4105-xx-A_16P_TopMnt_Horizontal"),
               "USB4105-GF-A", Manufacturer="GCT", MPN="USB4105-GF-A", LCSC="C3020560",
               Datasheet="https://gct.co/files/drawings/usb4105.pdf")
    j["VBUS"] = "VBUS"
    j["GND"] = "GND"
    j["SHIELD"] = "GND"
    j["CC1"] = "USB_CC1"
    j["CC2"] = "USB_CC2"
    j["D+"] = "USB_DP"   # A6 and B6 joined: either plug orientation
    j["D-"] = "USB_DM"   # A7 and B7 joined
    j["SBU1"] = NC
    j["SBU2"] = NC
    s.pwr_flag("VBUS")
    s.pwr_flag("GND")

    # Sink pull-downs Rd = 5.1 kohm (USB Type-C spec), and each CC to an ADC input through
    # 10 kohm (the RP2350's pad protection limits the current if CC is driven above IOVDD).
    R(s, "5.1k", "USB_CC1", "GND")
    R(s, "5.1k", "USB_CC2", "GND")
    R(s, "10k", "USB_CC1", "USB_CC1_ADC")
    R(s, "10k", "USB_CC2", "USB_CC2_ADC")

    # TPD4E05U06DQA: D+, D-, CC1, CC2. Source: https://www.ti.com/lit/ds/symlink/tpd4e05u06.pdf
    # (SLVSBO7O, August 2024), Table 4-2 "Pin Functions TPD4E05U06 DQA": D1+ 1, D1- 2, GND 3 and 8,
    # D2+ 4, D2- 5, NC 6, 7, 9, 10. KiCad's TPD4E05U06DQA symbol has these numbers; its
    # footprint USON-10_2.5x1.0mm_P0.5mm is package DQA0010A (pads 0.3 x 0.55, pitch 0.5).
    sym = kicad_symbol(d, "Power_Protection", "TPD4E05U06DQA")
    u = s.part("U", sym, footprint("Package_SON", "USON-10_2.5x1.0mm_P0.5mm"), "TPD4E05U06",
               Manufacturer=TI, MPN="TPD4E05U06DQAR", LCSC="C138714",
               Datasheet="https://www.ti.com/lit/ds/symlink/tpd4e05u06.pdf")
    u.connect(_1="USB_DP", _2="USB_DM", _4="USB_CC1", _5="USB_CC2", GND="GND")
    for n in ("6", "7", "9", "10"):
        u[n] = NC

    # TPD1E10B06DPY on VBUS: bidirectional, VRWM 5.5 V. Source:
    # https://www.ti.com/lit/ds/symlink/tpd1e10b06.pdf (SLLSEB1G, August 2024), Table 4-1 "Pin
    # Functions": pins 1 and 2, either one to ground; package DPY0002A (X1SON 0.6 x 1.0), which is
    # KiCad's Texas_DPY0002A_0.6x1mm_P0.65mm. KiCad's D_TVS (pins 1, 2) matches.
    sym = kicad_symbol(d, "Device", "D_TVS")
    dv = s.part("D", sym, footprint("Package_SON", "Texas_DPY0002A_0.6x1mm_P0.65mm"), "TPD1E10B06",
                Manufacturer=TI, MPN="TPD1E10B06DPYR", LCSC="C48260",
                Datasheet="https://www.ti.com/lit/ds/symlink/tpd1e10b06.pdf")
    dv.connect(_1="VBUS", _2="GND")


def _mux(s, d):
    # TPS2121RUX. Source: https://www.ti.com/lit/ds/symlink/tps2121.pdf (SLVSEA3F, August 2020),
    # section 6 "Pin Functions", VQFN-HR column: OUT 1 and 8, IN2 2, CP2 3, OV2 4, OV1 5, PR1 6,
    # IN1 7, ST 9, ILM 10, SS 11, GND 12. No exposed pad. Footprint: KiCad's
    # Texas_VQFN-HR-12_2x2.5mm_P0.5mm, checked against RUX0012A "Example board layout": four
    # 0.4 x 1.05 power pads (1, 2, 7, 8) at 0.7 pitch, 1.35 apart; eight 0.2 x 0.6 pads at 0.5 pitch,
    # 2.3 apart; pin 1 top left. Pad numbers equal pin numbers.
    sym = d.drawn_symbol(symlib.SymbolSpec("TPS2121", pins=[
        P("7", "IN1", PIN, "L"), P("2", "IN2", PIN, "L"), P("6", "PR1", IN, "L"), P("3", "CP2", IN, "L"),
        P("5", "OV1", IN, "L"), P("4", "OV2", IN, "L"),
        P("1", "OUT", POUT, "R"), P("8", "OUT", PAS, "R"), P("9", "ST", OC, "R"), P("10", "ILM", PAS, "R"),
        P("11", "SS", PAS, "R"), P("12", "GND", PIN, "B"),
    ], datasheet="https://www.ti.com/lit/ds/symlink/tps2121.pdf",
        description="2.8-22 V priority power mux, 4.5 A, VQFN-HR-12"))
    u = s.part("U", sym, footprint("Package_DFN_QFN", "Texas_VQFN-HR-12_2x2.5mm_P0.5mm"), "TPS2121",
               Manufacturer=TI, MPN="TPS2121RUXR", LCSC="C485916",
               Datasheet="https://www.ti.com/lit/ds/symlink/tps2121.pdf")
    u.connect(IN1="+5V_PI", IN2="VBUS", OUT="+5V_SYS", GND="GND", PR1="MUX_PR1", CP2="MUX_CP2",
              OV1="MUX_OV1", OV2="MUX_OV2", ST="PWR_SRC_ST", ILM="MUX_ILM", SS="MUX_SS")
    # XCOMP mode (section 10.3): PR1 from IN1, CP2 from IN2, compared; CP2 > VREF enables the
    # 5 us fast switchover. PR1 = VIN1 x 10/33.2 (1.54 V at 5.1 V); CP2 = VBUS x 10/37.4
    # (1.34 V at 5.0 V, above VREF 1.10 V max for VBUS >= 4.11 V). IN1 is used while
    # VIN1 > 0.888 x VBUS (4.44 V at VBUS 5.0 V). Without VBUS, CP2 = 0 and the device uses IN1
    # while PR1 > VREF (VIN1 > 3.52 V typ), and IN1 anyway while it is the only valid input.
    R(s, "23.2k", "+5V_PI", "MUX_PR1")
    R(s, "10k", "MUX_PR1", "GND")
    R(s, "27.4k", "VBUS", "MUX_CP2")
    R(s, "10k", "MUX_CP2", "GND")
    # Overvoltage (Equation 6): VOV = VREF x (44.2k + 10k)/10k = 1.06 x 5.42 = 5.75 V typ
    # (5.47 to 5.96 V over VREF 1.01 to 1.10 V): below the 6.0 V absolute maximum of the TLV757P
    # and TPS7A94 on +5V_SYS, above USB's 5.5 V maximum at typ.
    R(s, "44.2k", "+5V_PI", "MUX_OV1")
    R(s, "10k", "MUX_OV1", "GND")
    R(s, "44.2k", "VBUS", "MUX_OV2")
    R(s, "10k", "MUX_OV2", "GND")
    # Current limit (Equation 2): ILM = 65.2 / RILM^0.861 = 65.2 / 34^0.861 = 3.13 A typ, about
    # 2.6 to 3.6 A interpolating the 29.8k and 44.2k rows of 7.5. The worst case load is 2.34 A.
    R(s, "34k", "MUX_ILM", "GND")
    # Soft start (Table 9-1): CSS = 1 uF gives 88 V/s at 5 V: 57 ms to 5 V, inrush into about
    # 150 uF on +5V_SYS = 150 uF x 88 V/s = 13 mA.
    C(s, "1u", "MUX_SS", "GND")
    # ST is open drain (RST 6 to 20 kohm): high = IN1 (Pi) or no output, low = IN2 (USB).
    R(s, "10k", "PWR_SRC_ST", "+3V3")
    # Input capacitors: VBUS at most 10 uF (USB Type-C sink cBulk limit). SLVSEA3F 11 asks
    # only for low-ESR X5R/X7R ceramics close to IN1, IN2 and OUT: one each, no 100 nF.
    decouple(s, "+5V_PI", ("10u", "0805"))
    decouple(s, "VBUS", ("4.7u", "0603"))
    decouple(s, "+5V_SYS", ("22u", "1206"), ("22u", "1206"))
    # V5_SYS_ADC: +5V_SYS / 2 (5.5 V max -> 2.75 V), 10 nF for the ADC's sampling.
    R(s, "100k", "+5V_SYS", "V5_SYS_ADC")
    R(s, "100k", "V5_SYS_ADC", "GND")
    C(s, "10n", "V5_SYS_ADC", "GND")


def _tlv757(s, d, out, en):
    # TLV75733PDRV (WSON-6 2x2, RthJA 100 C/W JEDEC). Source:
    # https://www.ti.com/lit/ds/symlink/tlv757p.pdf (SBVS322C, March 2024), Table 4-1 "Pin
    # Functions", DRV column: OUT 1, NC 2 and 5, GND 3, EN 4, IN 6, thermal pad = GND. KiCad's
    # TLV75733PDRV symbol has these numbers and pad 7; its footprint
    # WSON-6-1EP_2x2mm_P0.65mm_EP1x1.6mm matches DRV0006A (EP 1.0 x 1.6, pitch 0.65).
    # CIN, COUT >= 1 uF (5.3); COUT <= 200 uF.
    sym = kicad_symbol(d, "Regulator_Linear", "TLV75733PDRV")
    u = s.part("U", sym, footprint("Package_SON", "WSON-6-1EP_2x2mm_P0.65mm_EP1x1.6mm"), "TLV75733P",
               Manufacturer=TI, MPN="TLV75733PDRVR", LCSC="C2868428",
               Datasheet="https://www.ti.com/lit/ds/symlink/tlv757p.pdf")
    u.connect(IN="+5V_SYS", OUT=out, EN=en, GND="GND")
    u["2"] = NC
    u["5"] = NC
    decouple(s, "+5V_SYS", "1u")
    decouple(s, out, ("10u", "0603"))     # COUT 1 to 200 uF (5.3); no 100 nF asked for


def _tps7a94(s, d, vin, out, rnr, fb_top, en):
    # TPS7A9401DSC. Source: https://www.ti.com/lit/ds/symlink/tps7a94.pdf (SBVS336C, June 2023),
    # "Pin Functions": IN 1 and 2, EN_UV 3, PG 4, FB_PG 5, GND 6, NR/SS 7, SNS 8, OUT 9 and 10,
    # thermal pad = GND. Package DSC0010J: KiCad's Texas_DSC0010J (pads 1 to 10, EP 11,
    # EP 1.65 x 2.4 as in the "Example board layout"; KiCad's pads are 0.85 x 0.28 where TI's
    # example is 0.6 x 0.24).
    try:
        d.symbol("TPS7A94")
        sym = "TPS7A94"
    except KeyError:
        sym = d.drawn_symbol(symlib.SymbolSpec("TPS7A94", pins=[
            P("1", "IN", PIN, "L"), P("2", "IN", PIN, "L"), P("3", "EN_UV", IN, "L"), P("5", "FB_PG", IN, "L"),
            P("7", "NR/SS", PAS, "L"),
            P("9", "OUT", POUT, "R"), P("10", "OUT", PAS, "R"), P("8", "SNS", IN, "R"), P("4", "PG", OC, "R"),
            P("6", "GND", PIN, "B"), P("11", "EP", PAS, "B"),
        ], datasheet="https://www.ti.com/lit/ds/symlink/tps7a94.pdf",
            description="1 A ultra-low-noise LDO, VOUT = 150 uA x RNR/SS, WSON-10"))
        sym = "TPS7A94"
    u = s.part("U", sym, footprint("Package_SON", "Texas_DSC0010J"), "TPS7A94",
               Manufacturer=TI, MPN="TPS7A9401DSCR", LCSC="C5220127",
               Datasheet="https://www.ti.com/lit/ds/symlink/tps7a94.pdf")
    nr, fb = f"{out.strip('+')}_NR", f"{out.strip('+')}_FBPG"
    u.connect(IN=vin, EN_UV=en, FB_PG=fb, GND="GND", EP="GND", OUT=out, SNS=out, PG=NC)
    u["NR/SS"] = nr
    # VOUT = INR/SS x RNR/SS (Equation 6), INR/SS = 150 uA +/-1 %; 0.1 % 25 ppm thin film.
    R(s, rnr, nr, "GND")
    C(s, "4.7u", nr, "GND", size="0603")   # CNR/SS 4.7 uF (the characterization value)
    # FB_PG (8.1.6): RFB_PG(BOTTOM) = 12.4k selects 100 % current limit (0.96 A min);
    # RFB_PG(TOP) = 12.4k x (VOUT / 0.2 V x 0.95 - 1) puts PG at 95 %.
    R(s, fb_top, out, fb)
    R(s, "12.4k", fb, "GND")
    # CIN, COUT 10 uF nominal (4.7 to 1000 uF, 6.3); no 100 nF asked for.
    decouple(s, vin, ("10u", "0805"))
    decouple(s, out, ("10u", "0805"))


def _boost(s, d):
    # TPS61089RNR. Source: https://www.ti.com/lit/ds/symlink/tps61089.pdf (SLVSD38C, August 2021),
    # Table 6-1 "Pin Functions": FSW 1, VCC 2, FB 3, COMP 4, GND 5, VOUT 6, EN 7, ILIM 8, VIN 9,
    # BOOT 10, SW 11. KiCad's TPS61089 symbol has these numbers and its footprint
    # Texas_VQFN-RNR0011A-11 is drawn from the same datasheet's RNR0011A land pattern.
    # The forced-PWM TPS610891 is "Product Preview" (Table 5), so the PFM part is used; at the
    # OCXO's 250 mA or more it runs in PWM.
    sym = kicad_symbol(d, "Regulator_Switching", "TPS61089")
    u = s.part("U", sym, footprint("Package_DFN_QFN", "Texas_VQFN-RNR0011A-11"), "TPS61089",
               Manufacturer=TI, MPN="TPS61089RNRR", LCSC="C165129",
               Datasheet="https://www.ti.com/lit/ds/symlink/tps61089.pdf")
    u.connect(VIN="+5V_SYS", EN="OCXO_PWR_EN", GND="GND", VOUT="+6V_BOOST", SW="BST_SW", BOOT="BST_BOOT",
              VCC="BST_VCC", FB="BST_FB", COMP="BST_COMP", ILIM="BST_ILIM", FSW="BST_FSW")
    R(s, "100k", "OCXO_PWR_EN", "GND")   # OCXO off at reset (interfaces.md)
    # Inductor: 4.7 uH, Isat 5.5 A, Irated 3.3 A, 26 mohm. Peak current at VIN 4.5 V, 0.62 A
    # out, eff 0.85, L -30 %: IDC = 6 x 0.62 / (4.5 x 0.85) = 0.97 A; IPP = 1 / (3.3u x
    # (1/1.5 + 1/4.5) x 500k) = 0.68 A; peak 1.31 A (Equations 6 to 8).
    kicad_symbol(d, "Device", "L")
    lp = s.part("L", "L", footprint("Inductor_SMD", "L_Sunlord_SWPA6045S"), "4.7u",
                Manufacturer="Sunlord", MPN="SWPA6045S4R7MT", LCSC="C78804",
                Datasheet="https://www.lcsc.com/product-detail/C78804.html")
    lp["1"], lp["2"] = "+5V_SYS", "BST_SW"
    # fSW (Equation 3): RFREQ = 4 x (1/fSW - tDELAY x VOUT/VIN) / CFREQ
    #   = 4 x (2.0 us - 86 ns x 6.0/5.0) / 24 pF = 316 kohm -> 500 kHz at VIN 5.0 V.
    # The on-time at VIN 5.25 V is (1 - 5.25 x 0.9 / 6) / 500 kHz = 420 ns > tON_min 180 ns.
    R(s, "316k", "BST_FSW", "BST_SW")
    # Peak current limit (Equation 4): ILIM = 1 030 000 / RILIM = 1.03e6 / 412k = 2.5 A typ,
    # 1.7 A min (0.8 A below, 9.2.2.3) > 1.31 A peak; 3.3 A max < Isat 5.5 A.
    R(s, "412k", "BST_ILIM", "GND")
    # Output (Equation 5): R1 = (VOUT - VREF) x R2 / VREF; VREF 1.212 V (PWM), R2 = 100k:
    # R1 = 395k -> 392k: VOUT = 1.212 x (1 + 392/100) = 5.96 V (5.84 to 6.08 V over VREF;
    # +1 % in PFM).
    R(s, "392k", "+6V_BOOST", "BST_FB")
    R(s, "100k", "BST_FB", "GND")
    # Compensation (Equations 17 to 19), fC = 10 kHz (below fSW/10 = 50 kHz and fRHPZ/5 = 32 kHz),
    # CO = 45 uF effective, RO = 6 / 0.62 = 9.7 ohm, D = 0.30, Rsense 0.08, GEA 190 uS:
    # R5 = 2 pi x 6 x 0.08 x 10k x 45u / (0.70 x 1.212 x 190u) = 8.4k -> 8.45k;
    # C5 = RO x CO / (2 R5) = 9.7 x 45u / 16.9k = 26 nF -> 27 nF; C6 = RESR x CO / R5 = 27 pF -> 22 pF.
    R(s, "8.45k", "BST_COMP", "BST_COMP_RC")
    C(s, "27n", "BST_COMP_RC", "GND")
    C(s, "22p", "BST_COMP", "GND")
    C(s, "100n", "BST_BOOT", "BST_SW")              # BOOT capacitor (Figure 9-1)
    C(s, "2.2u", "BST_VCC", "GND", size="0603")     # VCC: more than 1 uF (Table 6-1)
    decouple(s, "+5V_SYS", "100n", ("22u", "1206"))  # 0.1 uF at VIN, input bulk (9.2.2.6)
    decouple(s, "+6V_BOOST", ("22u", "1206"), ("22u", "1206"), ("22u", "1206"), "100n")  # 3 x 22 uF (9.2.2.7)

    # LC post-filter: 1 uH (Isat 4.78 A, 38 mohm) into 22 uF; f0 = 1 / (2 pi sqrt(1u x 30u))
    # = 29 kHz, -50 dB at 500 kHz. The 0.22 ohm + 22 uF leg damps the resonance (Z0 = 0.2 ohm).
    lf = s.part("L", "L", footprint("Inductor_SMD", "L_Sunlord_SWPA4020S"), "1u",
                Manufacturer="Sunlord", MPN="SWPA4020S1R0NT", LCSC="C91254",
                Datasheet="https://www.lcsc.com/product-detail/C91254.html")
    lf["1"], lf["2"] = "+6V_BOOST", "+6V_FILT"
    decouple(s, "+6V_FILT", ("22u", "1206"), "100n")
    R(s, "0.22", "+6V_FILT", "FILT_DAMP", size="0603")
    C(s, "22u", "FILT_DAMP", "GND", size="1206")
    s.pwr_flag("+6V_FILT")


def _ocxo_ldo(s, d):
    # TPS7A4701RGW. Source: https://www.ti.com/lit/ds/symlink/tps7a47.pdf (SBVS204G, May 2026),
    # Table 4-1 "Pin Functions": OUT 1 and 20, NC 2 and 17 to 19, SENSE/FB 3, 6P4V2 4, 6P4V1 5,
    # 3P2V 6, GND 7, 1P6V 8, 0P8V 9, 0P4V 10, 0P2V 11, 0P1V 12, EN 13, NR 14, IN 15 and 16, thermal
    # pad = GND. KiCad's TPS7A4701xRGW symbol omits the NC pins, so it is drawn here.
    # Footprint: KiCad's Texas_RGW0020A (EP pad 21, 3.15 x 3.15 as in RGW0020A's example layout).
    sym = d.drawn_symbol(symlib.SymbolSpec("TPS7A4701_RGW", pins=[
        P("15", "IN", PIN, "L"), P("16", "IN", PIN, "L"), P("13", "EN", IN, "L"), P("14", "NR", PAS, "L"),
        P("2", "NC", NCT, "L"), P("17", "NC", NCT, "L"), P("18", "NC", NCT, "L"), P("19", "NC", NCT, "L"),
        P("1", "OUT", POUT, "R"), P("20", "OUT", PAS, "R"), P("3", "SENSE/FB", IN, "R"),
        P("4", "6P4V2", IN, "R"), P("5", "6P4V1", IN, "R"), P("6", "3P2V", IN, "R"), P("8", "1P6V", IN, "R"),
        P("9", "0P8V", IN, "R"), P("10", "0P4V", IN, "R"), P("11", "0P2V", IN, "R"), P("12", "0P1V", IN, "R"),
        P("7", "GND", PIN, "B"), P("21", "EP", PAS, "B"),
    ], datasheet="https://www.ti.com/lit/ds/symlink/tps7a47.pdf",
        description="36 V 1 A low-noise LDO, ANY-OUT, VQFN-20 5x5"))
    u = s.part("U", sym, footprint("Package_DFN_QFN", "Texas_RGW0020A_VQFN-20-1EP_5x5mm_P0.65mm_EP3.15x3.15mm"),
               "TPS7A4701", Manufacturer=TI, MPN="TPS7A4701RGWR", LCSC="C90084",
               Datasheet="https://www.ti.com/lit/ds/symlink/tps7a47.pdf")
    # ANY-OUT (Equation 2): VOUT = 1.4 V + 3.2 V (3P2V) + 0.4 V (0P4V) = 5.00 V; SENSE to OUT.
    u.connect(IN="+6V_FILT", EN="OCXO_PWR_EN", NR="OCXO_LDO_NR", OUT="+5V_OCXO", GND="GND", EP="GND")
    u["SENSE/FB"] = "+5V_OCXO"
    u["3P2V"] = "GND"
    u["0P4V"] = "GND"
    for n in ("6P4V2", "6P4V1", "1P6V", "0P8V", "0P2V", "0P1V", "NC"):
        u[n] = NC   # "If not used, leave this pin floating"
    C(s, "1u", "OCXO_LDO_NR", "GND", size="0603")  # NR: 1 uF recommended (Table 4-1)
    decouple(s, "+6V_FILT", ("10u", "0805"))   # IN: 10 uF recommended (Table 4-1)
    decouple(s, "+5V_OCXO", ("47u", "1206"))   # OUT: 47 uF highly recommended (Table 4-1)


def _ref_ldo(s, d):
    # TPS7A4901DGN (+5V_REF; the TPS7A2050 is rated to 6.0 V in, and +6V_BOOST can reach
    # 6.14 V in PFM). Source: https://www.ti.com/lit/ds/symlink/tps7a49.pdf (SBVS121E, May 2015),
    # "Pin Functions": OUT 1, FB 2, NC 3, GND 4, EN 5, NR/SS 6, DNC 7, IN 8, PowerPAD open or
    # GND. Footprint: KiCad's HVSSOP-8-1EP_3x3mm_P0.65mm_EP1.57x1.89mm (DGN0008D example layout:
    # EP 1.57 x 1.89, pad 9).
    sym = d.drawn_symbol(symlib.SymbolSpec("TPS7A4901_DGN", pins=[
        P("8", "IN", PIN, "L"), P("5", "EN", IN, "L"), P("6", "NR/SS", PAS, "L"), P("3", "NC", NCT, "L"),
        P("1", "OUT", POUT, "R"), P("2", "FB", IN, "R"), P("7", "DNC", NCT, "R"),
        P("4", "GND", PIN, "B"), P("9", "EP", PAS, "B"),
    ], datasheet="https://www.ti.com/lit/ds/symlink/tps7a49.pdf",
        description="36 V 150 mA low-noise LDO, adjustable, HVSSOP-8"))
    u = s.part("U", sym, footprint("Package_SO", "HVSSOP-8-1EP_3x3mm_P0.65mm_EP1.57x1.89mm"), "TPS7A4901",
               Manufacturer=TI, MPN="TPS7A4901DGNR", LCSC="C16430",
               Datasheet="https://www.ti.com/lit/ds/symlink/tps7a49.pdf")
    u.connect(IN="+6V_FILT", EN="OCXO_PWR_EN", OUT="+5V_REF", FB="REF_LDO_FB", GND="GND", EP="GND",
              NC=NC, DNC=NC)
    u["NR/SS"] = "REF_LDO_NR"
    # VOUT = VFB x (1 + R1/R2), VFB 1.185 V: R2 = 100k, R1 = 324k -> 5.02 V.
    R(s, "324k", "+5V_REF", "REF_LDO_FB")
    R(s, "100k", "REF_LDO_FB", "GND")
    C(s, "10n", "+5V_REF", "REF_LDO_FB")   # CFF 10 nF (characterized value)
    C(s, "10n", "REF_LDO_NR", "GND")       # CNR/SS 10 nF (0 to 10 nF recommended)
    decouple(s, "+6V_FILT", ("10u", "0805"))    # CIN 2.2 uF min, 10 uF typ (6.3)
    decouple(s, "+5V_REF", ("10u", "0805"))     # COUT >= 2.2 uF


def build(d):
    s = d.sheet("power", "Power")
    _usb(s, d)
    _mux(s, d)
    # +3V3: always on (EN tied to IN). +3V3_GNSS: GNSS_PWR_EN, pulled up (on at reset).
    _tlv757(s, d, "+3V3", "+5V_SYS")
    _tlv757(s, d, "+3V3_GNSS", "GNSS_PWR_EN")
    # 10k: the RP2350's GPIOs reset with a 36 to 113 kohm pull-down, so the pull-up must win:
    # 3.3 V x 36k / (36k + 10k) = 2.58 V > the TLV757P's EN high threshold.
    R(s, "10k", "GNSS_PWR_EN", "+3V3")
    # +3V3_CLK: RNR = 3.3 V / 150 uA = 22.0k; FB_PG top 12.4k x (16.5 x 0.95 - 1) = 182k -> 187k
    # (TI's Table 8-1 value for 3.3 V, 95 %). Always on: EN_UV to IN (1.22 V threshold).
    _tps7a94(s, d, "+5V_SYS", "+3V3_CLK", "22.0k 0.1%", "187k", "+5V_SYS")
    # +1V8_SYN from +3V3_CLK: RNR = 1.8 V / 150 uA = 12.0k; FB_PG top 12.4k x (9 x 0.95 - 1)
    # = 93.6k -> 93.1k.
    _tps7a94(s, d, "+3V3_CLK", "+1V8_SYN", "12.0k 0.1%", "93.1k", "+3V3_CLK")
    _boost(s, d)
    _ocxo_ldo(s, d)
    _ref_ldo(s, d)

"""Sheet "measure": two AS6500 TDCs referenced to the OCXO, the edge pickers in front of
the clock-rate inputs, the 12 MHz TCXO with the XIN multiplexer, the external-input
multiplexers (U.FL footprints not populated in v1) and the TCXO's TMP117.

Channels follow the profile's "Measurement channels" table (design/hardware/gpsdo-hat.md).
Calculations, part choices and what is unverified: `notes_measure.md`.
"""

from __future__ import annotations

import symbols as symlib
from symbols import IN, NC as NCT, OUT, PAS, PIN, POUT, TRI, Pin

from design.bom_gnss_measure import c, flag_supplies, r, rn, stub_inputs
from design.common import NC, footprint, kicad_symbol, own_footprint

AS6500_DS = "https://www.sciosense.com/wp-content/uploads/2023/12/AS6500-Datasheet.pdf"

# ScioSense AS6500, datasheet DS000640 v4-00 (2020-02-28), AS6500_DS above: Figure 3 "AS6500
# QFN40" and Figure 4 "Pin Description of AS6500 QFN40". Pin 33 is REFOSCO (the table repeats
# "REFOSCI"; Figure 3 and the pin type "XOSC Driver Out" give REFOSCO). Pin 41 is the exposed
# pad of the QFN40 package (Figure 57: D2 = E2 = 4.7 mm); the datasheet does not name it, it is
# grounded like the device's grounds (see notes_measure.md).
AS6500 = symlib.SymbolSpec(
    "AS6500",
    reference="U",
    description="ScioSense AS6500 4-channel time-to-digital converter, SPI, QFN-40 6 x 6 mm",
    datasheet=AS6500_DS,
    pins=[
        Pin("2", "DVDD33", PIN, "T"), Pin("12", "DVDD33", PIN, "T"), Pin("40", "DVDD33", PIN, "T"),
        Pin("14", "RVDD33", PIN, "T"), Pin("20", "TVDD33", PIN, "T"), Pin("27", "TVDD33", PIN, "T"),
        Pin("15", "VDD18O", POUT, "T"), Pin("13", "DVDD18", PIN, "T"), Pin("18", "CVDD18", PIN, "T"),
        Pin("19", "TVDD18", PIN, "T"), Pin("31", "TVDD18", PIN, "T"),
        Pin("29", "STOP1", IN, "L"), Pin("28", "STOP2", IN, "L"), Pin("22", "STOP3", IN, "L"),
        Pin("21", "STOP4", IN, "L"), Pin("25", "REFCLK", IN, "L"), Pin("26", "RSTIDX", IN, "L"),
        Pin("24", "DISABLE", IN, "L"), Pin("32", "REFOSCI", IN, "L"), Pin("33", "REFOSCO", OUT, "L"),
        Pin("35", "SSN", IN, "R"), Pin("36", "SCK", IN, "R"), Pin("37", "MOSI", IN, "R"),
        Pin("38", "MISO", TRI, "R"), Pin("34", "INTERRUPT", OUT, "R"),
        Pin("4", "TSTO", PAS, "R"), Pin("5", "TSTO", PAS, "R"), Pin("6", "TSTO", PAS, "R"),
        Pin("7", "TSTO", PAS, "R"), Pin("9", "TSTO", PAS, "R"),
        Pin("1", "NC", NCT, "R"), Pin("3", "NC", NCT, "R"), Pin("8", "NC", NCT, "R"), Pin("10", "NC", NCT, "R"),
        Pin("11", "DGND", PIN, "B"), Pin("39", "DGND", PIN, "B"), Pin("16", "RGND", PIN, "B"),
        Pin("17", "CGND", PIN, "B"), Pin("23", "TGND", PIN, "B"), Pin("30", "TGND", PIN, "B"),
        Pin("41", "EP", PAS, "B"),
    ],
)

# TI SN74LVC1G74, SCES794G (revised September 2021),
# https://www.ti.com/lit/ds/symlink/sn74lvc1g74.pdf, "Pin Functions" (DCU, VSSOP-8): 1 CLK,
# 2 D, 3 ~Q, 4 GND, 5 Q, 6 ~CLR, 7 ~PRE, 8 VCC. KiCad has no 74LVC1G74 symbol.
LVC1G74 = symlib.SymbolSpec(
    "SN74LVC1G74DCU",
    reference="U",
    description="Single D flip-flop with preset and clear, VSSOP-8 (DCU)",
    datasheet="https://www.ti.com/lit/ds/symlink/sn74lvc1g74.pdf",
    pins=[
        Pin("2", "D", IN, "L"), Pin("1", "CLK", IN, "L"), Pin("6", "~{CLR}", IN, "L"),
        Pin("7", "~{PRE}", IN, "L"), Pin("5", "Q", OUT, "R"), Pin("3", "~{Q}", OUT, "R"),
        Pin("8", "VCC", PIN, "T"), Pin("4", "GND", PIN, "B"),
    ],
)

# Nexperia 74LVC1G157, product data sheet Rev. 12 (2023-08-15),
# https://www.lcsc.com/datasheet/lcsc_datasheet_2407241026_Nexperia-74LVC1G157GW-125_C135822.pdf
# Table 3 "Pin description" (TSSOP6 / SOT363-2): 1 I1, 2 GND, 3 I0, 4 Y, 5 VCC, 6 S.
# Table 4: S low -> Y = I0, S high -> Y = I1. KiCad has no 74LVC1G157 symbol.
LVC1G157 = symlib.SymbolSpec(
    "74LVC1G157GW",
    reference="U",
    description="Single 2-input multiplexer, TSSOP-6 (SOT363-2)",
    datasheet="https://www.lcsc.com/datasheet/lcsc_datasheet_2407241026_Nexperia-74LVC1G157GW-125_C135822.pdf",
    pins=[
        Pin("3", "I0", IN, "L"), Pin("1", "I1", IN, "L"), Pin("6", "S", IN, "L"),
        Pin("4", "Y", OUT, "R"), Pin("5", "VCC", PIN, "T"), Pin("2", "GND", PIN, "B"),
    ],
)

SIT_DS = "https://www.sitime.com/datasheet/SiT5356"
# SiTime SiT5356, datasheet Rev 1.08 (2023-01-01), SIT_DS above: Figure 2 "Pin Assignments" and
# Table 13 "Pin Description". Ordering code SiT5356AI-FQ-33N0-12.000000Y: TCXO, LVCMOS, F
# (5.0 x 3.2 mm), Q (+/-0.1 ppm), 3.3 V, pin 1 N (no connect), 12.000000 MHz, 1 ku reel.
# Pins 1, 2, 3, 5, 7, 8, 10 are no-connects in this ordering code; Layout Guidelines:
# "connect all NC pins to the ground plane".
SIT5356 = symlib.SymbolSpec(
    "SiT5356_TCXO",
    reference="Y",
    description="SiTime SiT5356 MEMS Super-TCXO, LVCMOS, 5.0 x 3.2 mm 10-lead (TCXO ordering code, pin 1 NC)",
    datasheet=SIT_DS,
    pins=[
        Pin("9", "VDD", PIN, "T"), Pin("6", "CLK", OUT, "R"), Pin("4", "GND", PIN, "B"),
        Pin("1", "NC", PAS, "L"), Pin("2", "NC", PAS, "L"), Pin("3", "NC", PAS, "L"),
        Pin("5", "NC", PAS, "L"), Pin("7", "NC", PAS, "L"), Pin("8", "NC", PAS, "L"),
        Pin("10", "NC", PAS, "L"),
    ],
)

V = "+3V3_CLK"


def build(d):
    s = d.sheet("measure", "Measurement")
    flag_supplies(s, ["GND", "+3V3", V])
    stub_inputs(s, {"mcu": ["SPI1_SCK", "SPI1_MOSI", "I2C_SCL"]})

    # Clock and timing inputs from other sheets whose driver can be off or high-impedance
    # (the Pi-side translators with the Pi off, Si5340 outputs disabled at reset, the LC99T
    # unpowered, the fan-out's XIN output): 100 kohm to ground keeps the CMOS inputs here
    # from floating. Negligible load at 10 to 54 MHz. MARKER_H and OCXO_PPS get theirs from
    # the array at the external-input multiplexers below.
    for n in ("PI_GPCLK_H", "ENS_10M_RB", "GNSS_CLK10", "CLK_OCXO_XIN"):
        r(s, "100k", n, "GND")

    # Control lines with defined states while the MCU is in reset (interfaces.md). EXT_SEL
    # (marker and OCXO PPS, not the external inputs) is in the multiplexers' array.
    r(s, "100k", "PICK_ARM", "GND")      # every picker cleared
    r(s, "100k", "XIN_SEL", "GND")       # XIN from the TCXO
    r(s, "100k", "TDC_RSTIDX", "GND")    # shared by both TDCs: one pull-down
    r(s, "10k", "TDC1_CS_N", V)          # TDCs deselected
    r(s, "10k", "TDC2_CS_N", V)

    _tcxo(s, d)

    # GNSS PPS: the LC99T drives it from +3V3_GNSS with VOH >= VCC - 0.4 V (HD Table 6),
    # while a STOP input wants VIH >= VDD33 - 0.4 V of +3V3_CLK (DS000640 Figure 6): equal
    # only if both rails are equal. A Schmitt buffer on +3V3_CLK restores the level and keeps
    # the long, multi-load GNSS_PPS net off the TDC pin.
    kicad_symbol(d, "74xGxx", "74LVC1G17")
    b = s.part("U", "74LVC1G17", footprint("Package_TO_SOT_SMD", "SOT-353_SC-70-5"), "SN74LVC1G17",
               Manufacturer="Texas Instruments", MPN="SN74LVC1G17DCKR", LCSC="C10425",
               Datasheet="https://www.ti.com/lit/ds/symlink/sn74lvc1g17.pdf")
    # SCES351Y "Pin Functions" (DCK): 1 NC, 2 A, 3 GND, 4 Y, 5 VCC; KiCad's symbol matches.
    b.connect(_1=NC, _2="GNSS_PPS", _3="GND", _4="TDC1_STOP1_SRC", _5=V)
    c(s, "100n", V, "GND")

    # Edge pickers (one per clock-rate input).
    _picker(s, d, "GNSS_CLK10", "TDC1_STOP3_SRC")
    _picker(s, d, "TCXO_12M", "TDC1_STOP4_SRC")
    _picker(s, d, "PI_GPCLK_H", "TDC2_STOP1_SRC")
    _picker(s, d, "ENS_10M_RB", "TDC2_STOP2_SRC")
    _picker(s, d, "EXT_10M_IN", "EXT_10M_PICKED")

    # External inputs (U.FL, not populated in v1) and their multiplexers. The two
    # multiplexers share EXT_SEL and sit together; one 4 x 100k array beside them holds
    # the pull-downs of every input of theirs that can float: MARKER_H (Pi off),
    # EXT_PPS_IN (U.FL not fitted), EXT_SEL (MCU in reset) and OCXO_PPS.
    _ext_input(s, d, "EXT_PPS", pull=False)
    _ext_input(s, d, "EXT_10M")
    _mux(s, d, "MARKER_H", "EXT_PPS_IN", "EXT_SEL", "TDC2_STOP3_SRC")
    _mux(s, d, "OCXO_PPS", "EXT_10M_PICKED", "EXT_SEL", "TDC2_STOP4_SRC")
    rn(s, "100k", [(n, "GND") for n in ("MARKER_H", "EXT_PPS_IN", "EXT_SEL", "OCXO_PPS")])

    _tdc(s, d, 1, ["TDC1_STOP1_SRC", "ENS_PPS", "TDC1_STOP3_SRC", "TDC1_STOP4_SRC"])
    _tdc(s, d, 2, ["TDC2_STOP1_SRC", "TDC2_STOP2_SRC", "TDC2_STOP3_SRC", "TDC2_STOP4_SRC"])

    _tmp117(s, d)


def _tcxo(s, d):
    d.drawn_symbol(SIT5356)
    y = s.part("Y", "SiT5356_TCXO", own_footprint("SiTime_SiT5356_10L_5.0x3.2mm"), "12.000 MHz",
               Manufacturer="SiTime", MPN="SiT5356AI-FQ-33N0-12.000000Y", LCSC="C1011952",
               Datasheet=SIT_DS)
    y["VDD"] = V
    y["GND"] = "GND"
    y["NC"] = "GND"
    y["CLK"] = "TCXO_CLK"
    # Table 13 note 10: 0.1 uF at VDD and 10 uF within 2 inches.
    c(s, "100n", V, "GND")
    c(s, "10u", V, "GND")
    # Output impedance 17 ohm at 3.3 V (Table 1); 33 ohm in series makes about the 50 ohm
    # trace, one source termination for both loads (picker and XIN mux).
    r(s, "33", "TCXO_CLK", "TCXO_12M")

    # XIN mux: I0 = TCXO (S low, the reset state), I1 = the OCXO's fan-out output.
    _mux(s, d, "TCXO_12M", "CLK_OCXO_XIN", "XIN_SEL", "MCU_XIN_SRC")
    r(s, "33", "MCU_XIN_SRC", "MCU_XIN")


def _picker(s, d, clock, out):
    """74LVC1G74 with D high and PRE inactive: the first rising edge of `clock` after
    PICK_ARM rises sets Q; PICK_ARM low clears it (SCES794G Table 8-1)."""
    d.drawn_symbol(LVC1G74)
    u = s.part("U", "SN74LVC1G74DCU", footprint("Package_SO", "VSSOP-8_2.3x2mm_P0.5mm"), "SN74LVC1G74",
               Manufacturer="Texas Instruments", MPN="SN74LVC1G74DCUR", LCSC="C70285",
               Datasheet=LVC1G74.datasheet)
    u["D"] = V
    u["~{PRE}"] = V
    u["CLK"] = clock
    u["~{CLR}"] = "PICK_ARM"
    u["Q"] = out
    u["~{Q}"] = NC
    u["VCC"] = V
    u["GND"] = "GND"
    c(s, "100n", V, "GND")


def _mux(s, d, i0, i1, sel, out):
    d.drawn_symbol(LVC1G157)
    u = s.part("U", "74LVC1G157GW", footprint("Package_TO_SOT_SMD", "SOT-363_SC-70-6"), "74LVC1G157",
               Manufacturer="Nexperia", MPN="74LVC1G157GW,125", LCSC="C135822",
               Datasheet=LVC1G157.datasheet)
    u.connect(I0=i0, I1=i1, S=sel, Y=out, VCC=V, GND="GND")
    c(s, "100n", V, "GND")


def _ext_input(s, d, name, pull=True):
    """U.FL, then 100 ohm series and a BAT54S clamp to the rails; all not populated in v1.
    A populated 100 kohm pull-down holds the multiplexer or picker input low meanwhile
    (`pull=False`: the caller places it, in an array)."""
    kicad_symbol(d, "Connector", "Conn_Coaxial")
    j = s.part("J", "Conn_Coaxial", footprint("Connector_Coaxial", "U.FL_Hirose_U.FL-R-SMT-1_Vertical"),
               f"U.FL {name}", dnp=True, Manufacturer="Hirose", MPN="U.FL-R-SMT-1(80)", LCSC="C88374",
               Datasheet="https://www.hirose.com/en/product/document?clcode=CL0331-0472-2-01&productname=U.FL-R-SMT-1(01)&series=U.FL&documenttype=Catalog&lang=en&documentid=D49662_en")
    j["In"] = f"{name}_J"
    j["Ext"] = "GND"
    r(s, "100", f"{name}_J", f"{name}_IN", dnp=True)
    # onsemi BAT54SLT1G, BAT54SLT1/D Rev. 15: pin 1 anode, 2 cathode, 3 cathode-anode;
    # KiCad's Diode:BAT54S has the same numbering.
    kicad_symbol(d, "Diode", "BAT54S")
    k = s.part("D", "BAT54S", footprint("Package_TO_SOT_SMD", "SOT-23"), "BAT54S", dnp=True,
               Manufacturer="onsemi", MPN="BAT54SLT1G", LCSC="C19726",
               Datasheet="https://www.onsemi.com/pdf/datasheet/bat54slt1-d.pdf")
    k["A"] = "GND"
    k["K"] = V
    k["COM"] = f"{name}_IN"
    if pull:
        r(s, "100k", f"{name}_IN", "GND")


def _tdc(s, d, n, stops):
    """AS6500 as in DS000640 section 9.3 Figure 56 (single 3.3 V supply, section 9.4):
    DVDD33 and RVDD33 from +3V3_CLK; TVDD33 through 10 ohm; VDD18O feeds DVDD18, and
    TVDD18/CVDD18 through 10 ohm from it; 10 ohm in series and 100 kohm to ground on
    each STOP (the four in one 4 x 100k array beside the chip) and on REFCLK; RSTIDX
    pulled down once in build(); DISABLE grounded; no quartz."""
    d.drawn_symbol(AS6500)
    u = s.part("U", "AS6500", footprint("Package_DFN_QFN", "QFN-40-1EP_6x6mm_P0.5mm_EP4.6x4.6mm"), "AS6500",
               Manufacturer="ScioSense", MPN="AS6500-FQFM", LCSC="C17394132", Datasheet=AS6500_DS)
    p = f"TDC{n}_"
    u["DVDD33"] = V
    u["RVDD33"] = V
    u["TVDD33"] = p + "TVDD33"
    u["VDD18O"] = p + "DVDD18"
    u["DVDD18"] = p + "DVDD18"
    u["CVDD18"] = p + "TVDD18"
    u["TVDD18"] = p + "TVDD18"
    for g in ("DGND", "RGND", "CGND", "TGND", "EP"):
        u[g] = "GND"
    u["TSTO"] = NC
    u["NC"] = NC
    u["REFOSCI"] = NC       # no quartz: Figure 4 "Not used: Open"
    u["REFOSCO"] = NC

    # Supplies and decoupling (Figure 56).
    c(s, "100n", V, "GND")                 # DVDD33 pins 40 and 2
    c(s, "100n", V, "GND")                 # DVDD33 pin 12, RVDD33 pin 14
    c(s, "22u", V, "GND", size="0805")
    # TVDD33 and TVDD18 are fed through 10 ohm (passive): flagged as supplies for ERC.
    s.pwr_flag(p + "TVDD33")
    s.pwr_flag(p + "TVDD18")
    r(s, "10", V, p + "TVDD33")
    c(s, "100n", p + "TVDD33", "GND")
    c(s, "100n", p + "TVDD33", "GND")      # second TVDD33 pin (27)
    c(s, "22u", p + "TVDD33", "GND", size="0805")
    c(s, "22u", p + "DVDD18", "GND", size="0805")
    r(s, "10", p + "DVDD18", p + "TVDD18")
    c(s, "100n", p + "TVDD18", "GND")
    c(s, "100n", p + "TVDD18", "GND")      # TVDD18 pin 31
    c(s, "22u", p + "TVDD18", "GND", size="0805")

    # Inputs: 10 ohm series at the pin side of the line (discrete: they carry the timed
    # edges), 100 kohm to ground at the pin. The four STOP pull-downs are one array: STOP1
    # to STOP4 are pins 29, 28, 22 and 21, all on the chip's third side.
    pins = []
    for i, src in enumerate(stops, start=1):
        pin = f"{p}STOP{i}"
        r(s, "10", src, pin)
        u[f"STOP{i}"] = pin
        pins.append(pin)
    rn(s, "100k", [(x, "GND") for x in pins])
    r(s, "10", f"TDC{n}_REFCLK", p + "REFCLK_PIN")
    r(s, "100k", p + "REFCLK_PIN", "GND")
    u["REFCLK"] = p + "REFCLK_PIN"
    u["RSTIDX"] = "TDC_RSTIDX"
    # DISABLE acts only when PIN_ENA_DISABLE is set, and then high disables the STOPs
    # (DS000640 8.4.4): grounded, the stops are never disabled.
    u["DISABLE"] = "GND"

    # SPI and interrupt.
    u["SSN"] = f"TDC{n}_CS_N"
    u["SCK"] = "SPI1_SCK"
    u["MOSI"] = "SPI1_MOSI"
    u["MISO"] = "SPI1_MISO"
    u["INTERRUPT"] = f"TDC{n}_INT_N"


def _tmp117(s, d):
    """TMP117 at 0x49 by the TCXO: ADD0 to V+ (SNOSD82D Table 7-1). Supply +3V3 (interfaces).
    KiCad's TMP117xxDRV matches SNOSD82D Table 5-1 (WSON: 1 SCL, 2 GND, 3 ALERT, 4 ADD0, 5 V+,
    6 SDA). The footprint omits the thermal pad: "should be left unsoldered for best
    measurement accuracy" (SNOSD82D section 9.1); the DRV0006B land pattern has none."""
    kicad_symbol(d, "Sensor_Temperature", "TMP117xxDRV")
    u = s.part("U", "TMP117xxDRV", own_footprint("TI_DRV0006B_WSON-6_2x2mm_P0.65mm_NoEP"), "TMP117",
               Manufacturer="Texas Instruments", MPN="TMP117AIDRVR", LCSC="C699536",
               Datasheet="https://www.ti.com/lit/ds/symlink/tmp117.pdf")
    u.connect(SCL="I2C_SCL", SDA="I2C_SDA", ADD0="+3V3", GND="GND")
    u["V+"] = "+3V3"
    u["ALERT"] = NC         # "can be left floating or connected to ground when not in use" (SNOSD82D page 33)
    c(s, "100n", "+3V3", "GND")

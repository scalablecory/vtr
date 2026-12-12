"""Sheet `ocxo`: the OCXO, its 3.3 V buffer and fan-out, the OCXO PPS retime flip-flop,
the control voltage (REF7040, two DAC8830, summing network, EFC filter and buffer) and
two TMP117 sensors.

Calculations, part choices and open items: `design/notes_ocxo.md`. Datasheets were
downloaded and read with `pdftotext -layout`; each symbol cites its source table.
"""

from __future__ import annotations

import symbols as symlib
from symbols import IN, OUT, BIDI, PIN, PAS, NC as NCT, Pin, SymbolSpec

from design.common import C, NC, R, FB, TP, footprint, kicad_symbol, own_footprint

TI = "Texas Instruments"


def ti(part: str) -> str:
    return f"https://www.ti.com/lit/ds/symlink/{part}.pdf"


def lcsc(c: str) -> str:
    return f"https://www.lcsc.com/product-detail/{c}.html"


# Passives with an orderable part, checked against LCSC's product records
# (wmsc.lcsc.com product detail, 2026-12-12): (kind, size, value) -> (maker, MPN, LCSC).
_UR = "UNI-ROYAL"
_SAM = "Samsung Electro-Mechanics"
_FH = "FH (Guangdong Fenghua)"
_YAGEO = "YAGEO"
PASSIVES = {
    # Thick film 1 % 0402
    ("R", "0402", "0"): (_UR, "0402WGF0000TCE", "C17168"),
    ("R", "0402", "15"): (_UR, "0402WGF150JTCE", "C25083"),
    ("R", "0402", "22"): (_UR, "0402WGF220JTCE", "C25092"),
    ("R", "0402", "27"): (_UR, "0402WGF270JTCE", "C25100"),
    ("R", "0402", "33"): (_UR, "0402WGF330JTCE", "C25105"),
    ("R", "0402", "100"): (_UR, "0402WGF1000TCE", "C25076"),
    ("R", "0402", "120"): (_UR, "0402WGF1200TCE", "C25079"),
    ("R", "0402", "140"): (_UR, "0402WGF1400TCE", "C25081"),
    ("R", "0402", "270"): (_UR, "0402WGF2700TCE", "C25099"),
    ("R", "0402", "820"): (_UR, "0402WGF8200TCE", "C25135"),
    ("R", "0402", "2.2k"): (_UR, "0402WGF2201TCE", "C25879"),
    ("R", "0402", "4.7k"): (_UR, "0402WGF4701TCE", "C25900"),
    ("R", "0402", "10k"): (_UR, "0402WGF1002TCE", "C25744"),
    ("R", "0603", "0"): (_UR, "0603WAF0000T5E", "C21189"),
    # Thin film 0.1 % 25 ppm/C 0603 (the EFC network)
    ("R", "0603", "1.00k"): (_YAGEO, "RT0603BRD071KL", "C110776"),
    ("R", "0603", "47.0k"): (_YAGEO, "RT0603BRD0747KL", "C326725"),
    ("R", "0603", "100k"): (_YAGEO, "RT0603BRD07100KL", "C122538"),
    # Capacitors
    ("C", "0402", "6p"): (_FH, "0402CG6R0C500NT", "C1575"),
    ("C", "0402", "100p"): (_FH, "0402CG101J500NT", "C1546"),
    ("C", "0402", "390p"): ("Murata", "GRM1555C1H391JA01D", "C76967"),
    ("C", "0402", "100n"): (_SAM, "CL05B104KO5NNNC", "C1525"),
    ("C", "0402", "1u"): (_SAM, "CL05A105KA5NQNC", "C52923"),
    ("C", "0603", "10n"): ("Murata", "GRM1885C1H103JA01J", "C2215227"),
    ("C", "0603", "10u"): (_SAM, "CL10A106KP8NNNC", "C19702"),
    ("C", "0805", "10u"): (_SAM, "CL21A106KAYNNNE", "C15850"),
    ("C", "1206", "220n"): ("Murata", "GRM31C5C1H224JE02L", "C464977"),
    # Inductors and beads
    ("L", "0805", "680n"): (_FH, "FHW0805UFR68JST", "C393987"),
    ("L", "0603", "1.2u"): (_FH, "FHW0603UF1R2JST", "C393979"),
    ("FB", "0603", "120R"): ("Murata", "BLM18PG121SN1D", "C14709"),
}

_DIELECTRIC = {"6p": "C0G", "100p": "C0G", "390p": "C0G", "10n": "C0G", "220n": "C0G",
               "100n": "X7R", "1u": "X5R", "10u": "X5R"}
_VOLTAGE = {"6p": "50V", "100p": "50V", "390p": "50V", "10n": "50V", "220n": "50V",
            "100n": "16V", "1u": "25V", "10u": "10V"}


def _src(kind, size, value):
    maker, mpn, code = PASSIVES[(kind, size, value)]
    return dict(Manufacturer=maker, MPN=mpn, LCSC=code, Datasheet=lcsc(code))


def r(s, value, a, b, *, size="0402", dnp=False):
    tol = "0.1%" if size == "0603" and value not in ("0",) else "1%"
    p = R(s, value, a, b, size=size, tol=tol, **_src("R", size, value))
    p.dnp = dnp
    return p


def c(s, value, a, b, *, size="0402", dnp=False):
    f = _src("C", size, value)
    v = "25V" if (size, value) == ("0805", "10u") else _VOLTAGE[value]
    p = C(s, value, a, b, size=size, dielectric=_DIELECTRIC[value], voltage=v, **f)
    p.dnp = dnp
    return p


def bypass(s, rail, values=("100n",), gnd="GND"):
    size = {"100n": "0402", "1u": "0402", "10u": "0805"}
    for v in values:
        c(s, v, rail, gnd, size=size[v])


def bead(s, a, b):
    return FB(s, "120R@100MHz", a, b, size="0603", **_src("FB", "0603", "120R"))


def supply_flags(s, nets):
    """Mark supplies driven when the `power` sheet is not part of this build (built
    alone, the rails have no regulator). Once per design."""
    d = s.design
    if any(x.name == "power" for x in d.sheets):
        return
    done = d.__dict__.setdefault("_clock_supply_flags", set())
    for n in nets:
        if n not in done:
            done.add(n)
            s.pwr_flag(n)


# 74LVC1G125 / 74AHCT1G125 / 74LVC1G74: KiCad's 74xGxx symbols. Their pin numbers were
# checked against TI's tables (cited where used).
def _buf_symbol(d, name):
    if name == "LVC":
        # SN74LVC1G125 SCES223U (rev. Aug 2026), "Pin Functions", DBV: 1 OE, 2 A, 3 GND,
        # 4 Y, 5 VCC. KiCad's SN74LVC1G125DBV matches.
        return kicad_symbol(d, "74xGxx", "SN74LVC1G125DBV")
    # SN74AHCT1G125 SCLS378P (rev. Mar 2024), Table 4-1: 1 OE, 2 A, 3 GND, 4 Y, 5 VCC.
    # KiCad's 74AHCT1G125 matches.
    return kicad_symbol(d, "74xGxx", "74AHCT1G125")


def lvc125(s, a, y, *, vcc="+3V3_CLK", oe="GND"):
    sym = _buf_symbol(s.design, "LVC")
    u = s.part("U", sym, footprint("Package_TO_SOT_SMD", "SOT-23-5"), "SN74LVC1G125",
               Manufacturer=TI, MPN="SN74LVC1G125DBVR", LCSC="C23654", Datasheet=ti("sn74lvc1g125"))
    u.connect(**{"1": oe, "2": a, "3": "GND", "4": y, "5": vcc})
    bypass(s, vcc)
    return u


def ahct125(s, a, y, *, vcc="+5V_SYS"):
    sym = _buf_symbol(s.design, "AHCT")
    u = s.part("U", sym, footprint("Package_TO_SOT_SMD", "SOT-23-5"), "SN74AHCT1G125",
               Manufacturer=TI, MPN="SN74AHCT1G125DBVR", LCSC="C7484", Datasheet=ti("sn74ahct1g125"))
    u.connect(**{"1": "GND", "2": a, "3": "GND", "4": y, "5": vcc})
    bypass(s, vcc)
    return u


def lvc74(s, clk, d_in, q, *, vcc="+3V3_CLK"):
    """A retime flip-flop: Q follows D on the rising edge of CLK; PRE and CLR held high."""
    # SN74LVC1G74 SCES794G (rev. Sep 2021), Pin Functions, DCU (VSSOP-8): 1 CLK, 2 D,
    # 3 Q-bar, 4 GND, 5 Q, 6 CLR-bar, 7 PRE-bar, 8 VCC. KiCad's 74AUC1G74 has the same
    # numbers and names (copied under the LVC name).
    sym = kicad_symbol(s.design, "74xGxx", "74AUC1G74", "74LVC1G74")
    u = s.part("U", sym, footprint("Package_SO", "VSSOP-8_2.3x2mm_P0.5mm"), "SN74LVC1G74",
               Manufacturer=TI, MPN="SN74LVC1G74DCUR", LCSC="C70285", Datasheet=ti("sn74lvc1g74"))
    u.connect(**{"1": clk, "2": d_in, "3": NC, "4": "GND", "5": q, "6": vcc, "7": vcc, "8": vcc})
    bypass(s, vcc)
    return u


def _ocxo_symbol(d):
    # CTI OSC5A2B02 (salvage): pin table from CTI's bottom-view table ("Vref 3, NC 4,
    # GND 2, Out 1, Vcc 5", the module specification page reproduced in VA3TO's
    # "Bliley / CTI 10 MHz OCXO Board" rev. A, May 2023, and DL6GL's copy:
    # https://dl6gl.de/media/files/ocxo-cti-osc5a2b02-datasheet.pdf). Pin 3 "Vref" is
    # the frequency-control input (0 to 4 V, >= 100 kohm, positive slope).
    spec = SymbolSpec("OSC5A2B02", reference="Y", description="CTI 10 MHz OCXO, 5 V, HCMOS, EFC 0-4 V",
                      datasheet="https://dl6gl.de/media/files/ocxo-cti-osc5a2b02-datasheet.pdf",
                      pins=[Pin("3", "EFC(Vref)", IN, "L"), Pin("4", "NC", NCT, "L"),
                            Pin("5", "VCC", PIN, "T"), Pin("2", "GND", PIN, "B"),
                            Pin("1", "OUT", OUT, "R")])
    return d.drawn_symbol(spec)


def _lmk1c1108_symbol(d):
    # LMK1C1108, SNAS814A (rev. Jan 2022), Table 5-1 Pin Functions, PW (TSSOP-16):
    # 1 CLKIN, 2 1G, 3 Y0, 4 GND, 5 VDD, 6 Y4, 7 GND, 8 Y6, 9 Y7, 10 VDD, 11 Y5,
    # 12 GND, 13 Y2, 14 VDD, 15 Y3, 16 Y1.
    pins = [Pin("1", "CLKIN", IN, "L"), Pin("2", "1G", IN, "L"),
            Pin("5", "VDD", PIN, "T"), Pin("10", "VDD", PIN, "T"), Pin("14", "VDD", PIN, "T"),
            Pin("4", "GND", PIN, "B"), Pin("7", "GND", PIN, "B"), Pin("12", "GND", PIN, "B")]
    for y, n in [(0, 3), (1, 16), (2, 13), (3, 15), (4, 6), (5, 11), (6, 8), (7, 9)]:
        pins.append(Pin(str(n), f"Y{y}", OUT, "R"))
    return d.drawn_symbol(SymbolSpec("LMK1C1108", pins, datasheet=ti("lmk1c1108"),
                                     description="1:8 LVCMOS clock buffer, synchronous output enable"))


def _ref70_symbol(d):
    # REF70, SNAS781G (rev. Sep 2023), Table 6-1 Pin Functions, DGK (VSSOP-8):
    # 1 EN, 2 VIN, 3 GND, 4 GND, 5 GND, 6 OUTS, 7 OUTF, 8 GND.
    pins = [Pin("2", "VIN", PIN, "L"), Pin("1", "EN", IN, "L"),
            Pin("7", "OUTF", "power_out", "R"), Pin("6", "OUTS", IN, "R"),
            Pin("3", "GND", PIN, "B"), Pin("4", "GND", PIN, "B"), Pin("5", "GND", PIN, "B"),
            Pin("8", "GND", PIN, "B")]
    return d.drawn_symbol(SymbolSpec("REF7040", pins, datasheet=ti("ref70"),
                                     description="4.096 V precision reference, 0.23 ppm p-p"))


def _dac8830_symbol(d):
    # DAC8830, SLAS449D (rev. Sep 2007), "Terminal Functions", D (SO-8): 1 VOUT, 2 AGND,
    # 3 VREF, 4 CS, 5 SCLK, 6 SDI, 7 DGND, 8 VDD.
    pins = [Pin("8", "VDD", PIN, "T"), Pin("3", "VREF", IN, "L"), Pin("4", "~{CS}", IN, "L"),
            Pin("5", "SCLK", IN, "L"), Pin("6", "SDI", IN, "L"), Pin("1", "VOUT", OUT, "R"),
            Pin("2", "AGND", PIN, "B"), Pin("7", "DGND", PIN, "B")]
    return d.drawn_symbol(SymbolSpec("DAC8830", pins, datasheet=ti("dac8830"),
                                     description="16-bit unbuffered voltage-output DAC, SPI"))


def _tmp117_symbol(d):
    # TMP117, SNOSD82D (rev. Sep 2022), Table 5-1 Pin Functions, DRV (WSON-6): 1 SCL,
    # 2 GND, 3 ALERT, 4 ADD0, 5 V+, 6 SDA. The thermal pad (KiCad's pad 7) "is not
    # connected to the device ground ... if soldered, it must be left floating or
    # grounded" (section 11.1): drawn as pin 7 and left unconnected. KiCad's
    # TMP117xxDRV symbol has no pin 7, so it is drawn here.
    pins = [Pin("5", "V+", PIN, "T"), Pin("1", "SCL", IN, "L"), Pin("6", "SDA", BIDI, "L"),
            Pin("4", "ADD0", IN, "L"), Pin("3", "ALERT", "open_collector", "R"),
            Pin("7", "EP", NCT, "R"), Pin("2", "GND", PIN, "B")]
    return d.drawn_symbol(SymbolSpec("TMP117xDRV", pins, datasheet=ti("tmp117"),
                                     description="0.1 C digital temperature sensor, I2C"))


def opa2387(s, *, a=None, b=None, vcc="+5V_REF"):
    """OPA2387 dual zero-drift op-amp, each half a unity follower: a/b = (in, out)."""
    # OPA2387, SBOS984G (rev. Sep 2023), Table 5-2, DGK (VSSOP-8): 1 OUT A, 2 -IN A,
    # 3 +IN A, 4 V-, 5 +IN B, 6 -IN B, 7 OUT B, 8 V+. KiCad's OPA2333xxDGK has the
    # same numbering (copied under this name).
    sym = kicad_symbol(s.design, "Amplifier_Operational", "OPA2333xxDGK", "OPA2387xDGK")
    u = s.part("U", sym, footprint("Package_SO", "VSSOP-8_3x3mm_P0.65mm"), "OPA2387",
               Manufacturer=TI, MPN="OPA2387DGKR", LCSC="C2861203", Datasheet=ti("opa2387"))
    ain, aout = a
    bin_, bout = b
    u.connect(**{"3": ain, "2": aout, "1": aout, "5": bin_, "6": bout, "7": bout,
                 "4": "GND", "8": vcc})
    bypass(s, vcc)
    return u


def tmp117(s, add0):
    sym = _tmp117_symbol(s.design) if "TMP117xDRV" not in s.design._symbols else "TMP117xDRV"
    u = s.part("U", sym, footprint("Package_SON", "WSON-6-1EP_2x2mm_P0.65mm_EP1x1.6mm"), "TMP117",
               Manufacturer=TI, MPN="TMP117AIDRVR", LCSC="C699536", Datasheet=ti("tmp117"))
    u.connect(**{"1": "I2C_SCL", "6": "I2C_SDA", "4": add0, "5": "+3V3", "2": "GND",
                 "3": NC, "7": NC})
    bypass(s, "+3V3")
    return u


def build(d):
    s = d.sheet("ocxo", "OCXO, fan-out, control voltage")
    supply_flags(s, ["GND", "+5V_OCXO", "+5V_REF", "+3V3_CLK", "+3V3"])

    # ---- OCXO -------------------------------------------------------------------
    y = s.part("Y", _ocxo_symbol(d), own_footprint("OCXO_CTI_OSC5A2B02_THT"), "OSC5A2B02 10 MHz",
               Manufacturer="CTI", MPN="OSC5A2B02", LCSC="-",
               Datasheet="https://dl6gl.de/media/files/ocxo-cti-osc5a2b02-datasheet.pdf")
    y.connect(**{"1": "OCXO_OUT", "2": "GND", "3": "OCXO_EFC", "4": NC, "5": "+5V_OCXO"})
    bypass(s, "+5V_OCXO", ("100n", "10u"))

    # Output: 5 V HCMOS (datasheet) into the 5 V-tolerant SN74LVC1G125 at 3.3 V. The
    # 100 ohm limits the edge current into the buffer's input and damps the stub. The
    # DNP parts turn the input into an AC-coupled, mid-rail-biased one in case a unit
    # turns out to give a sine (bench item; see the notes): fit C, both 10 k, drop R.
    r(s, "100", "OCXO_OUT", "OCXO_BUF_IN")
    c(s, "100n", "OCXO_OUT", "OCXO_BUF_IN", dnp=True)
    r(s, "10k", "+3V3_CLK", "OCXO_BUF_IN", dnp=True)
    r(s, "10k", "OCXO_BUF_IN", "GND", dnp=True)
    lvc125(s, "OCXO_BUF_IN", "OCXO_BUF_OUT")
    r(s, "33", "OCXO_BUF_OUT", "OCXO_CLK")   # Rs + Ro(~15 ohm) ~ 50 ohm trace

    # ---- Fan-out: LMK1C1108 (8 outputs; 7 used, 1 to a test point) -------------------
    # Output impedance 50 ohm typ at 3.3 V (SNAS814A, 6.5 Electrical Characteristics);
    # 15 ohm in series brings the source near a 50 to 65 ohm trace and slows the edge.
    # 1G (synchronous output enable, 300 k internal pull-down) is pulled up: always on.
    fan = s.part("U", _lmk1c1108_symbol(d), footprint("Package_SO", "TSSOP-16_4.4x5mm_P0.65mm"),
                 "LMK1C1108", Manufacturer=TI, MPN="LMK1C1108PWR", LCSC="C2868241",
                 Datasheet=ti("lmk1c1108"))
    bead(s, "+3V3_CLK", "FAN_VDD")
    s.pwr_flag("FAN_VDD")       # a local rail fed through the bead
    fan.connect(**{"1": "OCXO_CLK", "5": "FAN_VDD", "10": "FAN_VDD", "14": "FAN_VDD",
                   "4": "GND", "7": "GND", "12": "GND"})
    fan["2"] = "FAN_OE"
    r(s, "10k", "+3V3_CLK", "FAN_OE")
    bypass(s, "FAN_VDD", ("100n", "100n", "100n", "10u"))
    outs = {"Y0": "CLK_OCXO_XIN", "Y1": "TDC1_REFCLK", "Y2": "TDC2_REFCLK", "Y3": "SYN_REFIN",
            "Y4": "OCXO_10M_DRV", "Y5": "OCXO_10M_HDR", "Y6": "OCXO_PPS_CLK", "Y7": "TP_OCXO_SPARE"}
    for pin, net in outs.items():
        raw = f"FAN_{pin}"
        fan[pin] = raw
        r(s, "15", raw, net)
    TP(s, "TP_OCXO_SPARE")

    # ---- OCXO PPS: the MCU's PIO pulse retimed on an OCXO edge -----------------------
    lvc74(s, "OCXO_PPS_CLK", "OCXO_PPS_PIO", "OCXO_PPS")

    # ---- Control voltage --------------------------------------------------------------
    # REF7040: VIN 5.0 V (dropout 250 mV at 5 mA), EN tied to VIN, OUTS sensed at OUTF;
    # COUT 10 uF (stable 1 to 100 uF), CIN 0.1 uF + 1 uF (SNAS781G 7.9 and 8.x).
    ref = s.part("U", _ref70_symbol(d), footprint("Package_SO", "VSSOP-8_3x3mm_P0.65mm"), "REF7040",
                 Manufacturer=TI, MPN="REF7040QDGKR", LCSC="-", Datasheet=ti("ref70"))
    ref.connect(**{"2": "+5V_REF", "1": "+5V_REF", "7": "REF_4V096", "6": "REF_4V096",
                   "3": "GND", "4": "GND", "5": "GND", "8": "GND"})
    bypass(s, "+5V_REF", ("100n", "1u"))
    c(s, "10u", "REF_4V096", "GND", size="0805")

    # OPA2387 #1: A buffers the reference (the DAC8830's reference input is code-dependent,
    # >= 9 kohm: "the reference pin should be driven from a low impedance source",
    # SLAS449D p. 21); B buffers the coarse DAC (6.25 kohm output impedance).
    opa2387(s, a=("REF_4V096", "VREF_BUF"), b=("DACC_OUT", "EFC_COARSE"))
    # OPA2387 #2: A buffers the fine DAC; B buffers the filtered sum at the EFC pin
    # (the OCXO's EFC input is >= 100 kohm, so 47 kohm directly at the pin would divide).
    opa2387(s, a=("DACF_OUT", "EFC_FINE"), b=("EFC_FILT", "EFC_DRV"))

    dac = None
    for cs, out in (("DACC_CS_N", "DACC_OUT"), ("DACF_CS_N", "DACF_OUT")):
        sym = _dac8830_symbol(d) if dac is None else "DAC8830"
        dac = s.part("U", sym, footprint("Package_SO", "SOIC-8_3.9x4.9mm_P1.27mm"), "DAC8830",
                     Manufacturer=TI, MPN="DAC8830ICDR", LCSC="C527455", Datasheet=ti("dac8830"))
        dac.connect(**{"8": "+5V_REF", "3": "VREF_BUF", "4": cs, "5": "SPI1_SCK", "6": "SPI1_MOSI",
                       "1": out, "2": "GND", "7": "GND"})
        bypass(s, "+5V_REF", ("100n", "1u"))
    c(s, "100n", "VREF_BUF", "GND")

    # Sum: EFC_SUM = a * coarse + (1 - a) * fine, a = 100k / 101k = 0.990: fine span
    # 4.096 V * 0.0099 = 40.6 mV (+/- 20 mV), fine LSB 0.62 uV (6.2e-13 at 1 ppm/V).
    # Thin film 0.1 %, 25 ppm/C, placed together.
    r(s, "1.00k", "EFC_COARSE", "EFC_SUM", size="0603")
    r(s, "100k", "EFC_FINE", "EFC_SUM", size="0603")
    # Low-pass 47 kohm / 2 x 220 nF C0G: tau 21 ms, fc 7.7 Hz (2.2 uF C0G does not exist
    # as an MLCC; see the notes). Inside the guard ring, ground returned at the OCXO.
    r(s, "47.0k", "EFC_SUM", "EFC_FILT", size="0603")
    c(s, "220n", "EFC_FILT", "GND", size="1206")
    c(s, "220n", "EFC_FILT", "GND", size="1206")
    # Output buffer to the pin through 100 ohm (isolates the cable/pin capacitance), and
    # 10 nF C0G at the pin against RF pickup (100 ohm x 10 nF = 1 us).
    r(s, "100", "EFC_DRV", "OCXO_EFC")
    c(s, "10n", "OCXO_EFC", "GND", size="0603")
    TP(s, "OCXO_EFC")

    # ---- Temperature ------------------------------------------------------------------
    # TMP117 I2C address by ADD0: GND 0x48 (at the OCXO), SDA 0x4A (by the reference and
    # DACs) (SNOSD82D Table 7-2). ALERT not used. Pull-ups on `mcu`.
    tmp117(s, "GND")
    tmp117(s, "I2C_SDA")

"""Sourcing fields for the passives of the gnss and measure sheets.

Every passive carries Manufacturer, MPN, LCSC and Datasheet. The parts are JLCPCB basic
parts where one exists (Samsung, Uniroyal, Fenghua), else an extended part in stock at
LCSC when the table was made (2026-12-12; numbers checked against JLCPCB's part search).
`r()` and `c()` wrap `common.R` and `common.C` and refuse a value missing from the table,
so a part without a sourced MPN cannot slip in.
"""

from __future__ import annotations

from design.common import C, R, L

_LCSC = "https://www.lcsc.com/datasheet/lcsc_datasheet_"

# (value, size) -> (manufacturer, MPN, LCSC, datasheet, tolerance)
RES = {
    ("0", "0402"): ("UNI-ROYAL", "0402WGF0000TCE", "C17168", _LCSC + "2206010216_UNI-ROYAL-Uniroyal-Elec-0402WGF0000TCE_C17168.pdf", "jumper"),
    ("10", "0402"): ("UNI-ROYAL", "0402WGF100JTCE", "C25077", _LCSC + "2411221126_UNI-ROYAL-Uniroyal-Elec-0402WGF100JTCE_C25077.pdf", "1%"),
    ("33", "0402"): ("UNI-ROYAL", "0402WGF330JTCE", "C25105", _LCSC + "2205311900_UNI-ROYAL-Uniroyal-Elec-0402WGF330JTCE_C25105.pdf", "1%"),
    ("49.9", "0402"): ("UNI-ROYAL", "0402WGF499JTCE", "C25120", _LCSC + "2205311900_UNI-ROYAL-Uniroyal-Elec-0402WGF499JTCE_C25120.pdf", "1%"),
    ("100", "0402"): ("UNI-ROYAL", "0402WGF1000TCE", "C25076", _LCSC + "2205311900_UNI-ROYAL-Uniroyal-Elec-0402WGF1000TCE_C25076.pdf", "1%"),
    ("1k", "0402"): ("UNI-ROYAL", "0402WGF1001TCE", "C11702", _LCSC + "2206010216_UNI-ROYAL-Uniroyal-Elec-0402WGF1001TCE_C11702.pdf", "1%"),
    ("10k", "0402"): ("UNI-ROYAL", "0402WGF1002TCE", "C25744", _LCSC + "2411221126_UNI-ROYAL-Uniroyal-Elec-0402WGF1002TCE_C25744.pdf", "1%"),
    ("100k", "0402"): ("UNI-ROYAL", "0402WGF1003TCE", "C25741", _LCSC + "2206010100_UNI-ROYAL-Uniroyal-Elec-0402WGF1003TCE_C25741.pdf", "1%"),
    ("210k", "0402"): ("UNI-ROYAL", "0402WGF2103TCE", "C58827", _LCSC + "2205312345_UNI-ROYAL-Uniroyal-Elec-0402WGF2103TCE_C58827.pdf", "1%"),
    # 0.25 W: the antenna shunt carries up to 150 mA into a short (0.225 W).
    ("10", "1206"): ("UNI-ROYAL", "1206W4F100JT5E", "C17903", _LCSC + "2206010145_UNI-ROYAL-Uniroyal-Elec-1206W4F100JT5E_C17903.pdf", "1%"),
}

# (value, size) -> (manufacturer, MPN, LCSC, datasheet, dielectric, voltage)
CAP = {
    ("33p", "0402"): ("FH (Guangdong Fenghua)", "0402CG330J500NT", "C1562", _LCSC + "2304140030_FH--Guangdong-Fenghua-Advanced-Tech-0402CG330J500NT_C1562.pdf", "C0G", "50V"),
    ("100p", "0402"): ("Murata", "GRM1555C1H101JA01D", "C77177", _LCSC + "1811081617_Murata-Electronics-GRM1555C1H101JA01D_C77177.pdf", "C0G", "50V"),
    ("100n", "0402"): ("Samsung Electro-Mechanics", "CL05B104KO5NNNC", "C1525", _LCSC + "2304140030_Samsung-Electro-Mechanics-CL05B104KO5NNNC_C1525.pdf", "X7R", "16V"),
    ("1u", "0402"): ("Samsung Electro-Mechanics", "CL05A105KA5NQNC", "C52923", _LCSC + "2304140030_Samsung-Electro-Mechanics-CL05A105KA5NQNC_C52923.pdf", "X5R", "25V"),
    ("4.7u", "0402"): ("Samsung Electro-Mechanics", "CL05A475MP5NRNC", "C23733", _LCSC + "2304140030_Samsung-Electro-Mechanics-CL05A475MP5NRNC_C23733.pdf", "X5R", "10V"),
    ("10u", "0402"): ("Samsung Electro-Mechanics", "CL05A106MQ5NUNC", "C15525", _LCSC + "2208231630_Samsung-Electro-Mechanics-CL05A106MQ5NUNC_C15525.pdf", "X5R", "6.3V"),
    ("10u", "0805"): ("Samsung Electro-Mechanics", "CL21A106KAYNNNE", "C15850", _LCSC + "2304140030_Samsung-Electro-Mechanics-CL21A106KAYNNNE_C15850.pdf", "X5R", "25V"),
    ("22u", "0805"): ("Samsung Electro-Mechanics", "CL21A226MAQNNNE", "C45783", _LCSC + "2304140030_Samsung-Electro-Mechanics-CL21A226MAQNNNE_C45783.pdf", "X5R", "25V"),
}

# value -> (manufacturer, MPN, LCSC, datasheet, note)
IND = {
    # Bias-T choke: 68 nH (Quectel: at least 68 nH), SRF 2.5 GHz min, 320 mA, 1.128 ohm max
    # (Murata LQW15AN_80 series table: LQW15AN68NJ80D).
    "68n": ("Murata", "LQW15AN68NJ80D", "C2041537", "https://wmsc.lcsc.com/wmsc/upload/file/pdf/v2/lcsc/2304140030_Murata-Electronics-LQW15AN68NJ80D_C2041537.pdf", "wirewound, SRF >= 2.5 GHz, 320 mA"),
    # SAW matching: B2651 data sheet section 5, Lp2 = 3.9 nH at the input, Lp5 = 5.3 nH at the
    # output (5.1 nH is the nearest E-series value Murata makes in LQW15AN).
    "3.9n": ("Murata", "LQW15AN3N9C00D", "C98063", "https://wmsc.lcsc.com/wmsc/upload/file/pdf/v2/lcsc/2304140030_Murata-Electronics-LQW15AN3N9C00D_C98063.pdf", "wirewound, +/-0.2 nH"),
    "5.1n": ("Murata", "LQW15AN5N1C00D", "C113117", _LCSC + "2304140030_Murata-Electronics-LQW15AN5N1C00D_C113117.pdf", "wirewound, +/-0.2 nH"),
}


# 4-resistor 0402x4 convex arrays (UNI-ROYAL 4D02: "D" is the convex type, data sheet
# JLC-01-015 3.2), value -> (manufacturer, MPN, LCSC, datasheet, tolerance).
RNET = {
    "100k": ("UNI-ROYAL", "4D02WGJ0104TCE", "C25724",
             "https://datasheet.lcsc.com/datasheet/pdf/27ea7f29d169b3fd0e42802e546ced43.pdf?productCode=C25724",
             "5%"),
}


def rn(s, value, pairs):
    """A 4 x `value` array; `pairs` holds four (a, b) nets."""
    from design.common import RN4
    mfr, mpn, lcsc, ds, tol = RNET[value]
    return RN4(s, value, pairs, tol=tol, Manufacturer=mfr, MPN=mpn, LCSC=lcsc, Datasheet=ds)


def r(s, value, a, b, *, size="0402", dnp=False):
    mfr, mpn, lcsc, ds, tol = RES[(value, size)]
    return R(s, value, a, b, size=size, tol=tol, dnp=dnp, Manufacturer=mfr, MPN=mpn, LCSC=lcsc, Datasheet=ds)


def c(s, value, a, b, *, size="0402", dnp=False):
    mfr, mpn, lcsc, ds, diel, volt = CAP[(value, size)]
    return C(s, value, a, b, size=size, dielectric=diel, voltage=volt, dnp=dnp,
             Manufacturer=mfr, MPN=mpn, LCSC=lcsc, Datasheet=ds)


def c_nm(s, a, b, *, size="0402"):
    """A footprint for a matching capacitor, not mounted (value chosen on the bench)."""
    return C(s, "NM", a, b, size=size, dielectric="C0G", voltage="50V", dnp=True,
             Manufacturer="-", MPN="-", LCSC="-", Datasheet="-")


def l(s, value, a, b):
    from design.common import footprint
    mfr, mpn, lcsc, ds, note = IND[value]
    return L(s, value, a, b, footprint_id=footprint("Inductor_SMD", "L_0402_1005Metric"),
             Manufacturer=mfr, MPN=mpn, LCSC=lcsc, Datasheet=ds, Note=note, Size="0402")


def decouple(s, rail, values=("100n",), gnd="GND"):
    for v in values:
        size = "0805" if v == "22u" else "0402"
        c(s, v, rail, gnd, size=size)


def flag_supplies(s, nets):
    """Supplies come from the power sheet. Built without it (`--sheets gnss,measure`),
    flag them here so ERC sees them driven; with it, the power sheet drives them and a
    second PWR_FLAG would be a power-output conflict."""
    stub_inputs(s, {"power": nets})


def stub_inputs(s, by_sheet):
    """`by_sheet`: {sheet name: [nets that sheet drives and this one only reads]}.
    The sheets are built in build.py's SHEETS order, and every driver named here
    (power, pi, mcu, ocxo) comes before gnss and measure. When a driver sheet is not in
    the design (a partial build), its nets get a PWR_FLAG here, so ERC checks this sheet
    on its own; in the full build nothing is added."""
    present = {sh.name for sh in s.design.sheets}
    for sheet, nets in by_sheet.items():
        if sheet in present:
            continue
        for n in nets:
            if not any(n in sh.flags for sh in s.design.sheets):
                s.pwr_flag(n)

"""Passives and small parts used by the power and pi sheets, with their sourcing fields.

Each entry: value -> (Manufacturer, MPN, LCSC). LCSC numbers were looked up in
JLCPCB's parts search on 2026-12-12 (stock and basic/extended status in notes_power.md).
"""

from __future__ import annotations

from design.common import C as _C
from design.common import R as _R

_UNIROYAL = "UNI-ROYAL(Uniroyal Elec)"
_SAMSUNG = "Samsung Electro-Mechanics"

# 0402, 1 %, thick film, 62.5 mW (Uni-Royal 0402WGF series), unless the key says otherwise.
RES = {
    "33": (_UNIROYAL, "0402WGF330JTCE", "C25105"),
    "1k": (_UNIROYAL, "0402WGF1001TCE", "C11702"),
    "3.9k": (_UNIROYAL, "0402WGF3901TCE", "C51721"),
    "5.1k": (_UNIROYAL, "0402WGF5101TCE", "C25905"),
    "8.45k": (_UNIROYAL, "0402WGF8451TCE", "C270579"),
    "10k": (_UNIROYAL, "0402WGF1002TCE", "C25744"),
    "12.4k": (_UNIROYAL, "0402WGF1242TCE", "C11692"),
    "23.2k": (_UNIROYAL, "0402WGF2322TCE", "C25873"),
    "27.4k": (_UNIROYAL, "0402WGF2742TCE", "C26971"),
    "34k": (_UNIROYAL, "0402WGF3402TCE", "C48939"),
    "44.2k": (_UNIROYAL, "0402WGF4422TCE", "C25895"),
    "93.1k": (_UNIROYAL, "0402WGF9312TCE", "C25925"),
    "100k": (_UNIROYAL, "0402WGF1003TCE", "C25741"),
    "187k": (_UNIROYAL, "0402WGF1873TCE", "C25761"),
    "316k": (_UNIROYAL, "0402WGF3163TCE", "C25777"),
    "324k": (_UNIROYAL, "0402WGF3243TCE", "C113480"),
    "392k": (_UNIROYAL, "0402WGF3923TCE", "C27007"),
    "412k": (_UNIROYAL, "0402WGF4123TCE", "C27008"),
    # Thin film, 0.1 %, 25 ppm/C: the TPS7A94 output-setting resistors.
    "12.0k 0.1%": ("YAGEO", "RT0402BRD0712KL", "C784579"),
    "22.0k 0.1%": ("YAGEO", "RT0402BRD0722KL", "C326601"),
    # 0603, 1 %, 100 mW.
    "0.22 0603": (_UNIROYAL, "0603WAF220LT5E", "C20686"),
}

# value, size -> (Manufacturer, MPN, LCSC, dielectric, voltage)
CAP = {
    ("22p", "0402"): ("FOJAN", "FCC0402N220J500AT", "C5137569", "C0G", "50V"),
    ("10n", "0402"): (_SAMSUNG, "CL05B103KB5NNNC", "C15195", "X7R", "50V"),
    ("27n", "0402"): (_SAMSUNG, "CL05B273KO5NNNC", "C307430", "X7R", "16V"),
    ("100n", "0402"): (_SAMSUNG, "CL05B104KO5NNNC", "C1525", "X7R", "16V"),
    ("1u", "0402"): (_SAMSUNG, "CL05A105KA5NQNC", "C52923", "X5R", "25V"),
    ("1u", "0603"): (_SAMSUNG, "CL10B105KA8NNNC", "C29936", "X7R", "25V"),
    ("2.2u", "0603"): (_SAMSUNG, "CL10A225KO8NNNC", "C23630", "X5R", "16V"),
    ("4.7u", "0603"): (_SAMSUNG, "CL10A475KO8NNNC", "C19666", "X5R", "16V"),
    ("10u", "0603"): (_SAMSUNG, "CL10A106KP8NNNC", "C19702", "X5R", "10V"),
    ("10u", "0805"): (_SAMSUNG, "CL21A106KAYNNNE", "C15850", "X5R", "25V"),
    ("22u", "1206"): (_SAMSUNG, "CL31A226KAHNNNE", "C12891", "X5R", "25V"),
    ("47u", "1206"): (_SAMSUNG, "CL31A476MPHNNNE", "C96123", "X5R", "10V"),
}


def _lcsc_url(code: str) -> str:
    return f"https://www.lcsc.com/product-detail/{code}.html"


def R(s, value, a, b, *, size="0402"):
    key = value if size == "0402" or " " in value else f"{value} {size}"
    mfr, mpn, lcsc = RES[key]
    tol = "0.1%" if "0.1%" in key else "1%"
    return _R(s, value.split(" ")[0], a, b, size=size, tol=tol, Manufacturer=mfr, MPN=mpn, LCSC=lcsc,
              Datasheet=_lcsc_url(lcsc))


def C(s, value, a, b, *, size="0402"):
    mfr, mpn, lcsc, diel, volt = CAP[(value, size)]
    return _C(s, value, a, b, size=size, dielectric=diel, voltage=volt, Manufacturer=mfr, MPN=mpn, LCSC=lcsc,
              Datasheet=_lcsc_url(lcsc))


def decouple(s, rail, *values, gnd="GND"):
    """`values` as "100n" (0402) or ("10u", "0805")."""
    for v in values:
        value, size = (v, "0402") if isinstance(v, str) else v
        C(s, value, rail, gnd, size=size)

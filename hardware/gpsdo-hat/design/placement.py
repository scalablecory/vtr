"""The floorplan (plan item R9): outline, holes, anchored parts, keep-outs and zones.

Coordinates are millimetres from the board's top-left corner, x right, y down, with
the 40-pin header along the top edge (y = 52.5 in the HAT+ drawing is measured from
the edge opposite the header; here the board is drawn header-up, so that edge is at
y = 56 and the header row centre at y = 3.5).

Edges (design/hardware/gpsdo-hat.md, "Board"): left edge = antenna SMA and the GNSS
PPS SMA; bottom edge = USB-C, OCXO 10 MHz, ensemble 10 MHz and ensemble PPS SMAs.
"""

# HAT+ mechanical specification: 65 x 56.5 mm is the HAT; HAT+ allows 65 x 56, 3 mm
# corner radius, M2.5 holes 2.75 mm on a 58 x 49 mm rectangle 3.5 mm from the edges.
WIDTH = 65.0
HEIGHT = 56.0
CORNER = 3.0
HOLES = [(3.5, 3.5), (61.5, 3.5), (3.5, 52.5), (61.5, 52.5)]

# Footprints placed on the board only (not in the schematic): (library, name, x, y).
BOARD_ONLY = [("MountingHole", "MountingHole_2.7mm_M2.5", x, y) for x, y in HOLES]

# Parts fixed by the mechanics or the signal plan: ref -> (x, y, rotation degrees), or a
# dict: "at", "rot", "side" ("B" flips to the bottom), "pad" (place that pad at "at"
# instead of the origin) and "check" (pads that must land at given points).
#
# Rotation is KiCad's (counter-clockwise on screen, y down). The edge-launch SMA
# (Amphenol 132289) points +x with the board edge at local x = 2.54, so 180 puts it on
# the left edge at x = 2.54 and 270 on the bottom edge at y = 56 - 2.54. The USB4105's
# drawing puts the board edge at local y = 3.1.
EDGE_SMA = 2.54
_SMA_BOTTOM_Y = HEIGHT - EDGE_SMA

# The LC99T turned 180 degrees puts RF_IN (pad 16, local (8.5, 7.25)) on its left side,
# facing the antenna connector.
_GNSS = (24.0, 19.5)
_RF_IN_Y = _GNSS[1] - 7.25

ANCHORS: dict = {
    # The 40-pin socket hangs under the HAT (on the bottom side, pins through). HAT+:
    # pin 1 at (8.37, 4.77) from the corner by the SD card, odd pins on the inner row.
    "J201": {"at": (8.37, 4.77), "pad": "1", "rot": 270, "side": "B",
             "check": {"2": (8.37, 2.23), "3": (10.91, 4.77), "40": (56.63, 2.23)}},
    # Left edge: the antenna, level with the receiver's RF input; the GNSS PPS below it.
    "J501": (EDGE_SMA, _RF_IN_Y, 180),
    "U501": (_GNSS[0], _GNSS[1], 180),
    "J703": (EDGE_SMA, 33.0, 180),
    # Bottom edge: USB-C in the power corner, then OCXO 10 MHz, ensemble 10 MHz, ensemble PPS.
    "J101": (13.0, HEIGHT - 3.1, 0),
    "J701": (27.0, _SMA_BOTTOM_Y, 270),
    "J702": (40.0, _SMA_BOTTOM_Y, 270),
    "J704": (53.0, _SMA_BOTTOM_Y, 270),
    # The OCXO, centre right, turned so its EFC pin (3) faces the control-voltage
    # chain below-left of it and its output (1) faces the fan-out above-left.
    "Y401": (51.5, 27.5, 180),
    # The RP2350 between the receiver, the power corner and the measurement block.
    "U301": (25.0, 38.5, 0),
}

# A part with no signal tie to an anchor (a decoupling capacitor) is placed near the
# named anchor's pins on its rail.
NEAR: dict[str, str] = {}

GROUND_NETS = ["GND"]
RAIL_NETS = ["+5V_PI", "+3V3_PI", "VBUS", "+5V_SYS", "+3V3", "+3V3_GNSS", "+3V3_CLK",
             "+1V8_SYN", "+6V_BOOST", "+5V_OCXO", "+5V_REF"]

# Rectangles (x0, y0, x1, y1) no part may overlap: the hole keep-outs (6 mm pads on
# the Pi's standoffs) and the header's footprint area under the Pi connector.
PLACEMENT_KEEPOUTS = [(x - 3.1, y - 3.1, x + 3.1, y + 3.1) for x, y in HOLES]

# Footprints allowed under the board: at most 1.25 mm tall (the gap above the Pi 5's
# cooler is about 2 mm). Chip passives to 0805, test pads and diodes, and the low
# leaded and leadless IC packages; not SOIC (1.75 mm), not the power inductors,
# connectors, the OCXO or the receiver.
BOTTOM_FOOTPRINTS = (r"^(R|C|L|LED)_(0201|0402|0603|0805)_|^TestPoint_Pad|^D_SOD-(323|523)|"
                     r"^SOT-23|^SOT-3[56]3|^SC-70|^VSSOP|^MSOP|^TSSOP|^HVSSOP|^WSON|^USON|"
                     r"^TI_DRV|^Texas_(VQFN|DSC|RGW)|^SiTime|^SolderJumper|^QFN-40")
NEAR_TOP = 3.0
# How far from its pins a part may land (mm). The bottom under the OCXO is the board's
# reserve and lies about 30 mm from the clock and measurement parts.
SEARCH = 50.0

# Packed first, in this order, ahead of the size order: the parts whose position is the
# design (the antenna chain, the control-voltage node, the boost converter's loop).
_RF = ["D504", "C509", "C510", "R505", "C511", "FL501", "L502", "L503", "C512", "L501",
       "C507"]  # antenna ESD, DC block, pi network, SAW and its shunts, bias-T choke
FIRST = _RF + ["U502", "R509",                         # antenna supply and shunt
               "U404", "U405", "U406", "U407", "U408",  # reference, buffers, DACs
               "U107", "L102", "U108", "U109"]          # boost and OCXO LDOs
# Never under the board: the RF chain stays on the side of its ground-referenced line,
# and the boost converter's switching loop stays on top in the power corner (under the
# board it landed beneath the RP2350's ADC pins).
TOP_ONLY = set(_RF) | {"U107", "L102"}

EDGE_MARGIN = 0.5  # courtyard to board edge, mm (connectors overhang by design: anchored)
GAP = 0.25  # courtyard to courtyard, mm

# Extra copper zones and rule areas, filled in with the floorplan.
ZONES: list[dict] = []
KEEPOUTS: list[dict] = []

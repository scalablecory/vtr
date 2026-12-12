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

# Parts fixed by the mechanics or the signal plan: ref -> (x, y, rotation degrees).
# Filled when the sheets are merged (the references are assigned by the sheets).
ANCHORS: dict[str, tuple[float, float, float]] = {}

# A part with no signal tie to an anchor (a decoupling capacitor) is placed near the
# named anchor's pins on its rail.
NEAR: dict[str, str] = {}

GROUND_NETS = ["GND"]
RAIL_NETS = ["+5V_PI", "+3V3_PI", "VBUS", "+5V_SYS", "+3V3", "+3V3_GNSS", "+3V3_CLK",
             "+1V8_SYN", "+6V_BOOST", "+5V_OCXO", "+5V_REF"]

# Rectangles (x0, y0, x1, y1) no part may overlap: the hole keep-outs (6 mm pads on
# the Pi's standoffs) and the header's footprint area under the Pi connector.
PLACEMENT_KEEPOUTS = [(x - 3.1, y - 3.1, x + 3.1, y + 3.1) for x, y in HOLES]

EDGE_MARGIN = 0.5  # courtyard to board edge, mm (connectors overhang by design: anchored)
GAP = 0.25  # courtyard to courtyard, mm

# Extra copper zones and rule areas, filled in with the floorplan.
ZONES: list[dict] = []
KEEPOUTS: list[dict] = []

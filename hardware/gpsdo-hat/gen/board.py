"""Build the board from the design: runs in KiCad's Python (`pcbnew`), started by
`build.py pcb`.

  python3 board.py <project dir>            # place, zones, save, export the DSN
  python3 board.py --import <project dir>   # after Freerouting: import the SES, fill, save

Reads `build/netlist.json` (written by the schematic generator) and
`design/placement.py` (the floorplan: board outline, holes, anchored parts, keep-outs,
zones). Parts without an anchor are packed next to the anchored parts they share
signals with. Then the board is routed with Freerouting through a Specctra DSN/SES
round trip (decision 0065), the zones are filled and the board is saved.
"""

from __future__ import annotations

import importlib.util
import json
import math
import os
import sys

import pcbnew as P

MM = P.FromMM


def V(x, y):
    return P.VECTOR2I(MM(x), MM(y))


def load_placement(root):
    spec = importlib.util.spec_from_file_location("placement", os.path.join(root, "design", "placement.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class Rect:
    def __init__(self, x0, y0, x1, y1):
        self.x0, self.y0, self.x1, self.y1 = min(x0, x1), min(y0, y1), max(x0, x1), max(y0, y1)

    def overlaps(self, o, gap=0.0):
        return not (self.x1 + gap <= o.x0 or o.x1 + gap <= self.x0 or
                    self.y1 + gap <= o.y0 or o.y1 + gap <= self.y0)

    def inside(self, o, margin=0.0):
        return (self.x0 >= o.x0 + margin and self.y0 >= o.y0 + margin and
                self.x1 <= o.x1 - margin and self.y1 <= o.y1 - margin)


def courtyard(fp) -> Rect:
    """The footprint's courtyard (or its pads and body if it has none), board coordinates in mm."""
    box = None
    for item in fp.GraphicalItems():
        if item.GetLayer() in (P.F_CrtYd, P.B_CrtYd):
            bb = item.GetBoundingBox()
            box = bb if box is None else box.Merge(bb) or box
    if box is None:
        box = fp.GetBoundingBox(False)
    return Rect(P.ToMM(box.GetX()), P.ToMM(box.GetY()),
                P.ToMM(box.GetX() + box.GetWidth()), P.ToMM(box.GetY() + box.GetHeight()))


def add_outline(board, w, h, r):
    def seg(a, b):
        s = P.PCB_SHAPE(board)
        s.SetShape(P.SHAPE_T_SEGMENT)
        s.SetLayer(P.Edge_Cuts)
        s.SetWidth(MM(0.1))
        s.SetStart(V(*a))
        s.SetEnd(V(*b))
        board.Add(s)

    def arc(c, start_deg):
        s = P.PCB_SHAPE(board)
        s.SetShape(P.SHAPE_T_ARC)
        s.SetLayer(P.Edge_Cuts)
        s.SetWidth(MM(0.1))
        pts = []
        for k in (0, 45, 90):
            a = math.radians(start_deg + k)
            pts.append(V(c[0] + r * math.cos(a), c[1] - r * math.sin(a)))
        s.SetArcGeometry(pts[0], pts[1], pts[2])
        board.Add(s)

    seg((r, 0), (w - r, 0))
    seg((w, r), (w, h - r))
    seg((w - r, h), (r, h))
    seg((0, h - r), (0, r))
    arc((w - r, r), 0)
    arc((r, r), 90)
    arc((r, h - r), 180)
    arc((w - r, h - r), 270)


def add_zone(board, net, layer, pts, priority=0, min_width=0.2, clearance=0.25):
    z = P.ZONE(board)
    z.SetLayer(layer)
    if net is not None:
        z.SetNet(net)
    z.SetAssignedPriority(priority)
    z.SetMinThickness(MM(min_width))
    z.SetLocalClearance(MM(clearance))
    z.SetPadConnection(P.ZONE_CONNECTION_THERMAL)
    ol = z.Outline()
    ol.NewOutline()
    for x, y in pts:
        ol.Append(MM(x), MM(y))
    board.Add(z)
    return z


def add_keepout(board, layers, pts, *, tracks=False, vias=False, pours=True, footprints=False):
    z = P.ZONE(board)
    z.SetIsRuleArea(True)
    ls = P.LSET()
    for l in layers:
        ls.AddLayer(l)
    z.SetLayerSet(ls)
    z.SetDoNotAllowTracks(not tracks)
    z.SetDoNotAllowVias(not vias)
    z.SetDoNotAllowZoneFills(not pours)
    z.SetDoNotAllowFootprints(not footprints)
    z.SetDoNotAllowPads(not footprints)
    ol = z.Outline()
    ol.NewOutline()
    for x, y in pts:
        ol.Append(MM(x), MM(y))
    board.Add(z)


# JLCPCB JLC04161H-7628 (https://jlcpcb.com/impedance; design/hardware/gpsdo-hat-research/
# b5-fab.md): 1 oz outer, 0.5 oz inner copper, 7628 prepreg (Dk 4.4) both sides of a
# 1.065 mm core (Dk 4.6). ENIG: the QFNs and the module's pads want a flat finish.
STACKUP = [
    ("F.SilkS", "Top Silk Screen", None, None, None),
    ("F.Paste", "Top Solder Paste", None, None, None),
    ("F.Mask", "Top Solder Mask", 0.01, None, None),
    ("F.Cu", "copper", 0.035, None, None),
    ("dielectric 1", "prepreg", 0.2104, "7628", 4.4),
    ("In1.Cu", "copper", 0.0152, None, None),
    ("dielectric 2", "core", 1.065, "FR4", 4.6),
    ("In2.Cu", "copper", 0.0152, None, None),
    ("dielectric 3", "prepreg", 0.2104, "7628", 4.4),
    ("B.Cu", "copper", 0.035, None, None),
    ("B.Mask", "Bottom Solder Mask", 0.01, None, None),
    ("B.Paste", "Bottom Solder Paste", None, None, None),
    ("B.SilkS", "Bottom Silk Screen", None, None, None),
]


def write_stackup(pcb_path):
    """Put the fabricator's stackup into the saved board's setup (pcbnew's Python has
    no simple setter for it). KiCad keeps it on every later load and save."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    from sexpr import S, Sym, dumps, find, parse  # noqa: E402

    with open(pcb_path, encoding="utf-8") as f:
        tree = parse(f.read())
    setup = find(tree, "setup")
    setup[:] = [e for e in setup if not (isinstance(e, list) and e and e[0] == "stackup")]
    layers = []
    for name, kind, thick, material, er in STACKUP:
        items = [Sym("layer"), name, S("type", kind)]
        if kind in ("prepreg", "core"):
            items.append(S("color", "FR4 natural"))
        if thick is not None:
            items.append(S("thickness", thick))
        if material:
            items += [S("material", material), S("epsilon_r", er), S("loss_tangent", 0.02)]
        layers.append(items)
    stack = S("stackup", *layers, S("copper_finish", "ENIG"), S("dielectric_constraints", Sym("yes")))
    setup.insert(1, stack)
    with open(pcb_path, "w", encoding="utf-8") as f:
        f.write(dumps(tree) + "\n")


def main():
    root = os.path.abspath(sys.argv[1])
    pl = load_placement(root)
    net = json.load(open(os.path.join(root, "build", "netlist.json")))
    lib = os.path.join(root, "gpsdo-hat.pretty")
    pcb_path = os.path.join(root, "gpsdo-hat.kicad_pcb")

    board = P.CreateEmptyBoard()
    board.SetCopperLayerCount(4)
    ds = board.GetDesignSettings()
    ds.SetBoardThickness(MM(1.6))
    add_outline(board, pl.WIDTH, pl.HEIGHT, pl.CORNER)

    nets = {}

    def netinfo(name):
        if name not in nets:
            n = P.NETINFO_ITEM(board, name)
            board.Add(n)
            nets[name] = n
        return nets[name]

    for p in net["parts"]:
        for n in p["pads"].values():
            if n:
                netinfo(n)

    placed: list[tuple[str, Rect]] = []
    fps = {}
    # Board-only footprints (holes, logos): not in the schematic. build.py copies them
    # into the project library first.
    for i, (_lib, name, x, y) in enumerate(pl.BOARD_ONLY):
        fp = P.FootprintLoad(lib, name)
        fp.SetReference(f"H{i + 1}")
        fp.Reference().SetVisible(False)
        fp.SetPosition(V(x, y))
        fp.SetBoardOnly(True)
        fp.SetExcludedFromBOM(True)
        fp.SetExcludedFromPosFiles(True)
        board.Add(fp)
        placed.append((fp.GetReference(), courtyard(fp)))

    def make(p):
        lib_name = p["footprint"].split(":", 1)[1]
        fp = P.FootprintLoad(lib, lib_name)
        if fp is None:
            raise SystemExit(f"{p['ref']}: footprint {p['footprint']} not in {lib}")
        fp.SetFPID(P.LIB_ID("gpsdo-hat", lib_name))
        fp.SetReference(p["ref"])
        fp.SetValue(p["value"])
        fp.SetPath(P.KIID_PATH(p["path"]))
        fp.SetSheetname(p["sheet"])
        fp.SetSheetfile(p["sheetfile"])
        if p.get("dnp"):
            fp.SetDNP(True)
        if not p.get("in_bom", True):
            fp.SetExcludedFromBOM(True)
            fp.SetExcludedFromPosFiles(True)
        for pad in fp.Pads():
            n = p["pads"].get(pad.GetNumber())
            if n:
                pad.SetNet(netinfo(n))
        board.Add(fp)
        fps[p["ref"]] = fp
        return fp

    parts = {p["ref"]: p for p in net["parts"]}
    missing = [r for r in pl.ANCHORS if r not in parts]
    if missing:
        print("placement: anchors not in the design:", missing)
    for ref, (x, y, rot) in pl.ANCHORS.items():
        if ref not in parts:
            continue
        fp = make(parts[ref])
        fp.SetOrientationDegrees(rot)
        fp.SetPosition(V(x, y))
        placed.append((ref, courtyard(fp)))

    area = Rect(0, 0, pl.WIDTH, pl.HEIGHT)
    keepouts = [Rect(*k) for k in pl.PLACEMENT_KEEPOUTS]

    def pad_center(fp, netname):
        pts = [pd.GetPosition() for pd in fp.Pads() if pd.GetNetname() == netname]
        if not pts:
            return None
        return (sum(P.ToMM(q.x) for q in pts) / len(pts), sum(P.ToMM(q.y) for q in pts) / len(pts))

    ground = set(pl.GROUND_NETS)
    rails = set(pl.RAIL_NETS)

    def home(p):
        """Where the part wants to be: next to the anchored pads it shares a signal with
        (or, for a part on rails only, the nearest anchored pin on its rail)."""
        sig = [n for n in p["pads"].values() if n and n not in ground and n not in rails]
        pwr = [n for n in p["pads"].values() if n and n in rails]
        pts = []
        for ref, fp in fps.items():
            for n in sig:
                c = pad_center(fp, n)
                if c:
                    pts.append(c)
        if not pts and p["ref"] in pl.NEAR:
            fp = fps.get(pl.NEAR[p["ref"]])
            if fp:
                for n in pwr:
                    c = pad_center(fp, n)
                    if c:
                        pts.append(c)
        if not pts:
            for ref, fp in fps.items():
                for n in pwr:
                    c = pad_center(fp, n)
                    if c:
                        pts.append(c)
                        break
        if not pts:
            return (pl.WIDTH / 2, pl.HEIGHT / 2)
        return (sum(a for a, _ in pts) / len(pts), sum(b for _, b in pts) / len(pts))

    todo = [p for r, p in parts.items() if r not in pl.ANCHORS]
    # Larger parts first, then by how many signals tie them to anchors.
    for p in todo:
        p["_fp"] = make(p)
        c = courtyard(p["_fp"])
        p["_area"] = (c.x1 - c.x0) * (c.y1 - c.y0)
    todo.sort(key=lambda p: -p["_area"])
    unplaced = []
    for p in todo:
        fp = p["_fp"]
        hx, hy = home(p)
        best = None
        for rot in (0, 90):
            fp.SetOrientationDegrees(rot)
            fp.SetPosition(V(0, 0))
            c0 = courtyard(fp)
            w, h = c0.x1 - c0.x0, c0.y1 - c0.y0
            cx, cy = (c0.x0 + c0.x1) / 2, (c0.y0 + c0.y1) / 2
            step = 0.25
            found = None
            for ring in range(0, 240):
                r = ring * step
                n = max(1, int(2 * math.pi * r / step))
                for k in range(n):
                    a = 2 * math.pi * k / n
                    x, y = hx + r * math.cos(a), hy + r * math.sin(a)
                    cand = Rect(x - w / 2, y - h / 2, x + w / 2, y + h / 2)
                    if not cand.inside(area, pl.EDGE_MARGIN):
                        continue
                    if any(cand.overlaps(k2, 0.0) for k2 in keepouts):
                        continue
                    if any(cand.overlaps(o, pl.GAP) for _, o in placed):
                        continue
                    found = (r, x - cx, y - cy, cand)
                    break
                if found:
                    break
            if found and (best is None or found[0] < best[0]):
                best = (found[0], rot, found[1], found[2], found[3])
        if best is None:
            unplaced.append(p["ref"])
            fp.SetPosition(V(pl.WIDTH + 10, 10 + len(unplaced) * 3))
            continue
        _, rot, x, y, cand = best
        fp.SetOrientationDegrees(rot)
        fp.SetPosition(V(x, y))
        placed.append((p["ref"], cand))
    print(f"placement: {len(placed)} placed, {len(unplaced)} did not fit: {unplaced}")

    # Zones and keep-outs.
    gnd = netinfo("GND")
    full = [(0, 0), (pl.WIDTH, 0), (pl.WIDTH, pl.HEIGHT), (0, pl.HEIGHT)]
    for layer, prio in ((P.In1_Cu, 0), (P.B_Cu, 0), (P.F_Cu, 0)):
        add_zone(board, gnd, layer, full, prio)
    for z in getattr(pl, "ZONES", []):
        add_zone(board, netinfo(z["net"]), getattr(P, z["layer"]), z["pts"], z.get("priority", 1))
    for k in getattr(pl, "KEEPOUTS", []):
        add_keepout(board, [getattr(P, l) for l in k["layers"]], k["pts"],
                    tracks=k.get("tracks", False), vias=k.get("vias", False), pours=k.get("pours", False))

    P.SaveBoard(pcb_path, board)
    write_stackup(pcb_path)
    if unplaced:
        print("board saved unrouted: parts did not fit")
        return 2
    board = P.LoadBoard(pcb_path)
    dsn = os.path.join(root, "build", "gpsdo-hat.dsn")
    if not P.ExportSpecctraDSN(board, dsn):
        raise SystemExit("DSN export failed")
    print("dsn:", dsn)
    return 0


def import_session():
    """Second half, after Freerouting ran on the host: tracks in, zones filled, saved."""
    root = os.path.abspath(sys.argv[2])
    pcb_path = os.path.join(root, "gpsdo-hat.kicad_pcb")
    ses = os.path.join(root, "build", "gpsdo-hat.ses")
    board = P.LoadBoard(pcb_path)
    if not P.ImportSpecctraSES(board, ses):
        raise SystemExit("SES import failed")
    P.ZONE_FILLER(board).Fill(board.Zones())
    P.SaveBoard(pcb_path, board)
    print("routed board saved:", pcb_path)
    return 0


if __name__ == "__main__":
    sys.exit(import_session() if sys.argv[1] == "--import" else main())

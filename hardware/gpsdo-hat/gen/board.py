"""Build the board from the design: runs in KiCad's Python (`pcbnew`), started by
`build.py pcb`.

  python3 board.py <project dir>            # place, zones, save, export the DSN
  python3 board.py --import <project dir>   # after Freerouting: import the SES, fill, save

Reads `build/netlist.json` (written by the schematic generator) and
`design/placement.py` (the floorplan: board outline, holes, anchored parts, keep-outs,
zones). Parts without an anchor are packed next to the anchored parts they share
signals with. Then the board is routed with Freerouting through a Specctra DSN/SES
round trip (decision 0087), the zones are filled and the board is saved.
"""

from __future__ import annotations

import importlib.util
import json
import math
import os
import sys

import pcbnew as P

MM = P.FromMM


_IO = None


def load_footprint(lib, name):
    """One KiCad-format plugin for every load. pcbnew.FootprintLoad guesses the library
    type and builds a plugin per call; after a few hundred calls KiCad 10.0.9 corrupts its
    heap (malloc abort in GuessPluginTypeFromLibPath)."""
    global _IO
    if _IO is None:
        _IO = P.PCB_IO_MGR.FindPlugin(P.PCB_IO_MGR.KICAD_SEXP)
    return _IO.FootprintLoad(lib, name)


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
            # Merge in place and keep the first box: Merge returns a reference that SWIG
            # wraps as an owned object, and dropping either proxy frees the box twice.
            if box is None:
                box = bb
            else:
                box.Merge(bb)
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


# JLCPCB JLC06161H-1080 (https://jlcpcb.com/impedance, read 2026-12-12): 1 oz outer,
# 0.5 oz inner copper; 1080 prepreg (Dk 3.91) under each outer layer, two 0.55 mm cores
# (Dk 4.6) and 7628 (Dk 4.4) between them; 1.594 mm. Layers: F signal and parts, In1
# ground, In2 and In3 signal, In4 ground, B signal and parts. The thin prepreg keeps every
# outer trace close to its ground (and the 50 ohm line narrow). ENIG: the QFNs and the
# module's pads want a flat finish. The 4-layer JLC04161H-7628 board could not be routed
# at this density (2026-12-12).
STACKUP = [
    ("F.SilkS", "Top Silk Screen", None, None, None),
    ("F.Paste", "Top Solder Paste", None, None, None),
    ("F.Mask", "Top Solder Mask", 0.01, None, None),
    ("F.Cu", "copper", 0.035, None, None),
    ("dielectric 1", "prepreg", 0.0764, "1080", 3.91),
    ("In1.Cu", "copper", 0.0152, None, None),
    ("dielectric 2", "core", 0.55, "FR4", 4.6),
    ("In2.Cu", "copper", 0.0152, None, None),
    ("dielectric 3", "prepreg", 0.2104, "7628", 4.4),
    ("In3.Cu", "copper", 0.0152, None, None),
    ("dielectric 4", "core", 0.55, "FR4", 4.6),
    ("In4.Cu", "copper", 0.0152, None, None),
    ("dielectric 5", "prepreg", 0.0764, "1080", 3.91),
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
    board.SetCopperLayerCount(6)
    # The ground layers are planes: the DSN marks them power layers, which Freerouting
    # does not route on.
    for layer in (P.In1_Cu, P.In4_Cu):
        board.SetLayerType(layer, P.LT_POWER)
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
        fp = load_footprint(lib, name)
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
        fp = load_footprint(lib, lib_name)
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
    errors = []
    for ref, a in pl.ANCHORS.items():
        if ref not in parts:
            continue
        if not isinstance(a, dict):
            a = {"at": (a[0], a[1]), "rot": a[2]}
        fp = make(parts[ref])
        fp.SetPosition(V(0, 0))
        if a.get("side") == "B":
            fp.Flip(V(0, 0), P.FLIP_DIRECTION_LEFT_RIGHT)
        fp.SetOrientationDegrees(a.get("rot", 0))
        x, y = a["at"]
        if "pad" in a:  # place by a pad's position, not the footprint's origin
            pad = fp.FindPadByNumber(a["pad"])
            off = pad.GetPosition()
            fp.SetPosition(V(x - P.ToMM(off.x), y - P.ToMM(off.y)))
        else:
            fp.SetPosition(V(x, y))
        for num, (cx, cy) in a.get("check", {}).items():
            got = fp.FindPadByNumber(num).GetPosition()
            gx, gy = P.ToMM(got.x), P.ToMM(got.y)
            if abs(gx - cx) > 0.01 or abs(gy - cy) > 0.01:
                errors.append(f"{ref} pad {num} at ({gx:.2f}, {gy:.2f}), wanted ({cx}, {cy})")
        placed.append((ref, courtyard(fp)))
    if errors:
        raise SystemExit("placement: " + "; ".join(errors))

    # Packing on an occupancy grid: a candidate is checked with one bytearray scan per
    # row, so the search stays fast for hundreds of parts.
    # One grid per side. A footprint blocks its own side with its courtyard and the
    # other side with the pads it has there (through-hole pins, an edge connector's
    # bottom ground pads).
    CELL = 0.25
    gw, gh = int(math.ceil(pl.WIDTH / CELL)), int(math.ceil(pl.HEIGHT / CELL))
    occ = {"F": [bytearray(gw) for _ in range(gh)], "B": [bytearray(gw) for _ in range(gh)]}

    def span(r: Rect, grow=0.0):
        return (int(math.floor((r.x0 - grow) / CELL)), int(math.ceil((r.x1 + grow) / CELL)),
                int(math.floor((r.y0 - grow) / CELL)), int(math.ceil((r.y1 + grow) / CELL)))

    def mark(side, r: Rect, grow=0.0):
        g = occ[side]
        x0, x1, y0, y1 = span(r, grow)
        x0, x1, y0, y1 = max(0, x0), min(gw, x1), max(0, y0), min(gh, y1)
        if x1 > x0:
            for y in range(y0, y1):
                g[y][x0:x1] = b"\x01" * (x1 - x0)

    def bbox_mm(bb):
        return Rect(P.ToMM(bb.GetX()), P.ToMM(bb.GetY()),
                    P.ToMM(bb.GetX() + bb.GetWidth()), P.ToMM(bb.GetY() + bb.GetHeight()))

    def mark_fp(fp):
        own = "B" if fp.IsFlipped() else "F"
        other = "F" if own == "B" else "B"
        mark(own, courtyard(fp), pl.GAP)
        layer = P.F_Cu if other == "F" else P.B_Cu
        for pd in fp.Pads():
            if pd.IsOnLayer(layer):
                mark(other, bbox_mm(pd.GetBoundingBox()), pl.GAP)

    margin = int(math.ceil(pl.EDGE_MARGIN / CELL))
    for g in occ.values():
        for y in range(gh):
            for x in list(range(margin)) + list(range(gw - margin, gw)):
                g[y][x] = 1
            if y < margin or y >= gh - margin:
                g[y][:] = b"\x01" * gw
    for k in pl.PLACEMENT_KEEPOUTS:
        mark("F", Rect(*k))
        mark("B", Rect(*k))
    for fp in list(board.GetFootprints()):
        mark_fp(fp)
    # Parts low enough for the underside (decision in design/hardware/gpsdo-hat.md,
    # "Board"): chip passives up to 0603 and test pads.
    import re as _re
    bottom_ok = _re.compile(getattr(pl, "BOTTOM_FOOTPRINTS",
                                    r"^(R|C|L)_(0201|0402|0603)_|^TestPoint_Pad"))

    # Pad positions of everything placed so far, by net.
    net_pts: dict[str, list] = {}

    def record(fp):
        for pd in fp.Pads():
            n = pd.GetNetname()
            if n:
                q = pd.GetPosition()
                net_pts.setdefault(n, []).append((P.ToMM(q.x), P.ToMM(q.y), fp.GetReference()))

    for ref in fps:
        record(fps[ref])

    ground = set(pl.GROUND_NETS)
    rails = set(pl.RAIL_NETS)

    # A part on rails and ground only (a decoupling capacitor) belongs to the IC drawn
    # just before it on its sheet: the sheets call decouple() right after the IC.
    owner: dict[str, str] = {}
    last_ic: dict[str, str] = {}
    for p in net["parts"]:
        nets_ = {n for n in p["pads"].values() if n}
        if p["ref"].startswith("U") or p["ref"].startswith("Y"):
            last_ic[p["sheet"]] = p["ref"]
        elif nets_ and all(n in rails or n in ground or n.split("/")[-1].startswith("+")
                           for n in nets_):
            if p["sheet"] in last_ic:
                owner[p["ref"]] = pl.NEAR.get(p["ref"], last_ic[p["sheet"]])

    def home(p):
        """Where the part wants to be: by the placed pads it shares a signal with; a
        rail-only part by its IC's pins on that rail."""
        me = p["ref"]
        sig = [n for n in p["pads"].values() if n and n not in ground and n not in rails]
        pts = [(x, y) for n in sig for (x, y, r) in net_pts.get(n, []) if r != me]
        if not pts and me in owner:
            ic = owner[me]
            pwr = [n for n in p["pads"].values() if n and n not in ground]
            pts = [(x, y) for n in pwr for (x, y, r) in net_pts.get(n, []) if r == ic]
            if not pts and ic in fps and ic in placed_refs:
                c = fps[ic].GetPosition()
                pts = [(P.ToMM(c.x), P.ToMM(c.y))]
        if not pts:
            pwr = [n for n in p["pads"].values() if n and n not in ground]
            pts = [(x, y) for n in pwr for (x, y, r) in net_pts.get(n, [])[:1]]
        if not pts:
            return (pl.WIDTH / 2, pl.HEIGHT / 2)
        return (sum(a for a, _ in pts) / len(pts), sum(b for _, b in pts) / len(pts))

    def fits(g, x0, y0, cw, ch):
        if x0 < 0 or y0 < 0 or x0 + cw > gw or y0 + ch > gh:
            return False
        for y in range(y0, y0 + ch):
            if g[y].find(1, x0, x0 + cw) != -1:
                return False
        return True

    def search(fp, side, hcx, hcy):
        """Nearest spot on `side` within SEARCH mm of (hcx, hcy) cells, either rotation."""
        g = occ[side]
        best = None
        for rot in (0, 90):
            fp.SetOrientationDegrees(rot)
            fp.SetPosition(V(0, 0))
            c0 = courtyard(fp)
            cw = int(math.ceil((c0.x1 - c0.x0) / CELL))
            ch = int(math.ceil((c0.y1 - c0.y0) / CELL))
            # Pads this part also has on the other side (through-hole pins, thermal
            # vias in an exposed pad), as cell rectangles relative to the courtyard
            # corner: they must land on free space there too.
            other = occ["F" if side == "B" else "B"]
            olayer = P.F_Cu if side == "B" else P.B_Cu
            through = []
            for pd in fp.Pads():
                if pd.IsOnLayer(olayer):
                    r = bbox_mm(pd.GetBoundingBox())
                    through.append((int(math.floor((r.x0 - c0.x0) / CELL)),
                                    int(math.ceil((r.x1 - c0.x0) / CELL)),
                                    int(math.floor((r.y0 - c0.y0) / CELL)),
                                    int(math.ceil((r.y1 - c0.y0) / CELL))))

            def clear(x0, y0):
                for a, b, c, e in through:
                    if not fits(other, x0 + a, y0 + c, b - a, e - c):
                        return False
                return True

            found = None
            # A part with no room within SEARCH mm of its pins is reported, not packed far
            # away: a full-board search per part costs minutes, and the answer is a
            # floorplan change anyway.
            for d in range(0, int(getattr(pl, "SEARCH", 20.0) / CELL)):
                if best is not None and d * CELL > best[0]:
                    break
                # The square ring of cells at Chebyshev distance d, nearest first.
                if d == 0:
                    ring = [(hcx, hcy)]
                else:
                    ring = ([(hcx + k, hcy - d) for k in range(-d, d + 1)] +
                            [(hcx + k, hcy + d) for k in range(-d, d + 1)] +
                            [(hcx - d, hcy + k) for k in range(-d + 1, d)] +
                            [(hcx + d, hcy + k) for k in range(-d + 1, d)])
                cands = [(math.hypot(cx - hcx, cy - hcy), cx, cy) for cx, cy in ring]
                for dist, cx, cy in sorted(cands):
                    if (fits(g, cx - cw // 2, cy - ch // 2, cw, ch) and
                            clear(cx - cw // 2, cy - ch // 2)):
                        found = (dist * CELL, cx, cy)
                        break
                if found:
                    break
            if found and (best is None or found[0] < best[0]):
                best = (found[0], rot, found[1], found[2], cw, ch,
                        (c0.x0 + c0.x1) / 2, (c0.y0 + c0.y1) / 2)
        return best

    placed_refs = {r for r, _ in placed}
    todo = [p for r, p in parts.items() if r not in pl.ANCHORS]
    for i, p in enumerate(todo):
        p["_fp"] = make(p)
        p["_fp"].SetPosition(V(pl.WIDTH + 20, 5 + (i % 50)))
        c = courtyard(p["_fp"])
        p["_area"] = (c.x1 - c.x0) * (c.y1 - c.y0)
    # ICs and other large parts first, so their passives find their pins placed.
    first = {r: i for i, r in enumerate(getattr(pl, "FIRST", []))}
    todo.sort(key=lambda p: (first.get(p["ref"], len(first)), -p["_area"]))
    top_only = set(getattr(pl, "TOP_ONLY", ()))
    unplaced = []
    n_bottom = 0
    for p in todo:
        fp = p["_fp"]
        hx, hy = home(p)
        hcx, hcy = int(hx / CELL), int(hy / CELL)
        best = search(fp, "F", hcx, hcy)
        # A low passive goes under the board when the top has no room within
        # NEAR_TOP mm of its pins and the bottom has a nearer spot.
        if (p["ref"] not in top_only and bottom_ok.search(p["footprint"].split(":")[1]) and
                (best is None or best[0] > getattr(pl, "NEAR_TOP", 3.0))):
            fp.SetOrientationDegrees(0)
            fp.SetPosition(V(0, 0))
            fp.Flip(V(0, 0), P.FLIP_DIRECTION_LEFT_RIGHT)
            under = search(fp, "B", hcx, hcy)
            if under is not None and (best is None or under[0] < best[0]):
                best = under
                n_bottom += 1
            else:
                fp.SetOrientationDegrees(0)
                fp.SetPosition(V(0, 0))
                fp.Flip(V(0, 0), P.FLIP_DIRECTION_LEFT_RIGHT)
        if best is None:
            unplaced.append(p["ref"])
            fp.SetPosition(V(pl.WIDTH + 10, 10 + len(unplaced) * 3))
            continue
        _, rot, cx, cy, cw, ch, ox, oy = best
        x0, y0 = cx - cw // 2, cy - ch // 2
        mx, my = (x0 + cw / 2) * CELL, (y0 + ch / 2) * CELL
        fp.SetOrientationDegrees(rot)
        fp.SetPosition(V(mx - ox, my - oy))
        mark_fp(fp)
        placed.append((p["ref"], courtyard(fp)))
        placed_refs.add(p["ref"])
        record(fp)
    print(f"placement: {len(placed)} placed ({n_bottom} on the bottom), "
          f"{len(unplaced)} did not fit: {unplaced}", flush=True)

    # Zones and keep-outs.
    gnd = netinfo("GND")
    full = [(0, 0), (pl.WIDTH, 0), (pl.WIDTH, pl.HEIGHT), (0, pl.HEIGHT)]
    for layer, prio in ((P.In1_Cu, 0), (P.In4_Cu, 0), (P.B_Cu, 0), (P.F_Cu, 0)):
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
    # The export runs in a fresh process: this one still holds the empty board's project,
    # and a reload here keeps its (absent) net classes.
    import subprocess
    return subprocess.run([sys.executable, os.path.abspath(__file__), "--export", root]).returncode


def export_dsn():
    root = os.path.abspath(sys.argv[2])
    board = load_with_classes(os.path.join(root, "gpsdo-hat.kicad_pcb"))
    dsn = os.path.join(root, "build", "gpsdo-hat.dsn")
    if not P.ExportSpecctraDSN(board, dsn):
        raise SystemExit("DSN export failed")
    check_dsn_classes(dsn)
    print("dsn:", dsn)
    return 0


def load_with_classes(pcb_path):
    """Load the board with the project's net classes applied to its nets. LoadBoard
    reads the classes and their patterns from the .kicad_pro but does not assign them:
    without the synchronisation the DSN put every net in one class at KiCad's built-in
    0.2 mm width and clearance (found 2026-12-12, after hours of routing that could not
    leave the 0.4 mm-pitch QFNs)."""
    board = P.LoadBoard(pcb_path)
    board.SynchronizeNetsAndNetClasses(True)
    return board


def check_dsn_classes(dsn):
    """Refuse a DSN that lost the project's net classes."""
    text = open(dsn, encoding="utf-8").read()
    for cls in ("Power", "RF50"):
        if f"(class {cls} " not in text:
            raise SystemExit(f"DSN has no {cls} class: the net classes were not applied")


def import_session():
    """Second half, after Freerouting ran on the host: tracks in, zones filled, saved."""
    root = os.path.abspath(sys.argv[2])
    pcb_path = os.path.join(root, "gpsdo-hat.kicad_pcb")
    ses = os.path.join(root, "build", "gpsdo-hat.ses")
    board = load_with_classes(pcb_path)
    if not P.ImportSpecctraSES(board, ses):
        raise SystemExit("SES import failed")
    P.ZONE_FILLER(board).Fill(board.Zones())
    P.SaveBoard(pcb_path, board)
    print("routed board saved:", pcb_path)
    return 0


if __name__ == "__main__":
    modes = {"--import": import_session, "--export": export_dsn}
    sys.exit(modes.get(sys.argv[1], main)())

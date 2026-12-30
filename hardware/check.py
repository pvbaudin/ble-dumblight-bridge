"""Automated checks on the exported meshes and on the closed assemblies.  python check.py [30pin 38pin]
Run build.py first. Exits with status 1 if anything fails. These are geometry checks: nothing here replaces a print."""
import sys
from dataclasses import replace
from pathlib import Path

import numpy as np
import shapely
import trimesh

from enclosure import Design, box, gauge, parts
from params import BOARDS

HERE = Path(__file__).parent
LAYER, MIN_WALL, MAX_OVERHANG, MAX_SPAN, BED = 0.2, 0.78, 0.25, 1.0, 180
fails = []


def report(ok, text):
    print(("  ok    " if ok else "  FAIL  ") + text)
    if not ok:
        fails.append(text)


def layers(mesh):
    zs = np.arange(LAYER / 2, mesh.bounds[1][2], LAYER)
    out = []
    for z in zs:
        s = mesh.section(plane_origin=[0, 0, z], plane_normal=[0, 0, 1])
        if s is None:
            out.append(shapely.Polygon())
            continue
        rings = [shapely.Polygon(p[:, :2]).buffer(0) for p in s.discrete if len(p) > 3]
        area = shapely.Polygon()
        for r in sorted(rings, key=lambda r: -r.area):       # even-odd fill
            area = area.symmetric_difference(r)
        out.append(area)
    return zs, out


def check_mesh(name):
    print(name)
    m = trimesh.load(HERE / "stl" / f"{name}.stl")
    report(m.is_watertight and m.is_winding_consistent and m.volume > 0 and m.body_count == 1,
           f"watertight, one body, {m.volume / 1000:.1f} cm3")
    e = m.extents
    report(max(e[:2]) <= BED, f"size {e[0]:.1f} x {e[1]:.1f} x {e[2]:.1f} mm fits a {BED} mm bed")
    zs, ls = layers(m)
    # walls: what disappears when each layer is opened with a disc of the minimum wall width
    thin = []
    for z, a in zip(zs, ls):
        lost = a.difference(a.buffer(-MIN_WALL / 2).buffer(MIN_WALL / 2 + 0.01))
        thin += [(g.area, z, g.centroid.x, g.centroid.y) for g in shapely.get_parts(lost) if g.area > 0.15]
    thin.sort(reverse=True)
    report(not thin, f"no wall under {MIN_WALL} mm in any layer" + (f": {len(thin)} spots, worst (area, z, x, y) {np.round(thin[0], 2)}" if thin else ""))
    # overhangs: distance from each unsupported point to the layer below
    worst = (0, 0, 0, 0)
    for i in range(1, len(ls)):
        new = ls[i].difference(ls[i - 1].buffer(MAX_OVERHANG))
        for g in shapely.get_parts(new):
            if g.area < 0.02 or g.geom_type != "Polygon":
                continue
            pts = shapely.points(shapely.get_coordinates(shapely.segmentize(g, 0.3)))
            pts = np.append(pts, shapely.point_on_surface(g))
            d = float(shapely.distance(pts, ls[i - 1]).max())
            if d > worst[0]:
                worst = (d, zs[i], g.centroid.x, g.centroid.y)
    report(worst[0] <= MAX_SPAN, f"largest unsupported reach {worst[0]:.2f} mm at z={worst[1]:.1f} (limit {MAX_SPAN})"
           + (f", x={worst[2]:.1f} y={worst[3]:.1f}" if worst[0] > MAX_SPAN else ""))


def vol(a, b):
    v = a.intersect(b)
    return sum(s.Volume() for s in v.solids().vals())


def check_assembly(board, power, ps):
    label = "passthrough" if power else "simple"
    print(f"{label}_{board.name} assembly")
    d = Design(board, power)
    base, lid = ps[f"{label}_base"][0], ps[f"{label}_lid"][0]
    report(vol(base, lid) < 1e-3, "lid and base do not intersect when closed")
    # the snaps must really hold: lifting the lid 0.8 mm has to collide with the ridges
    report(vol(base, lid.translate((0, 0, 0.8))) > 0.5, f"snap ridges block the lid ({d.c.snap - d.c.lip_gap:.2f} mm engagement)")
    whole, base = base, Design(board, power, replace(d.c, grip=None)).base()  # the ribs touch the board on purpose
    cases = {"nominal board": {}, "0.8 wider": dict(dw=0.8), "0.6 longer": dict(dl=0.55),
             "0.5 shorter, pushed in": dict(dl=-0.5, dy=1.0), "shifted sideways": dict(dx=0.4), "shifted, other way": dict(dx=-0.4)}
    for text, kw in cases.items():
        bad = {k: round(vol(p, s), 3) for k, s in d.mock_board(**kw).items() for p in (base, lid) if vol(p, s) > 1e-3}
        report(not bad, f"board clear of the case: {text} {bad or ''}")
    for text, change in {"tall parts (USB 3.1, buttons 3.5)": dict(usb_h=3.1, button_h=3.5)}.items():
        m = Design(board, power)
        m.b = replace(board, **change)
        bad = {k: round(vol(p, s), 3) for k, s in m.mock_board().items() for p in (base, lid) if vol(p, s) > 1e-3}
        report(not bad, f"board clear of the case: {text} {bad or ''}")
    ribs = d.ribs()
    for text, kw, most in (("nominal board, pushed to the front", dict(dy=-0.5), 0.3), ("0.6 wider", dict(dw=0.6, dy=-0.5), 3.0),
                           ("0.5 longer", dict(dl=0.5, dy=-0.5), 3.0)):
        m = d.mock_board(**kw)
        v = vol(ribs, m["pcb"])
        report(v < most, f"ribs squeeze a board, {text}: {v:.2f} mm3")
    report(vol(ribs, d.mock_board(dy=-0.5)["headers"]) < 1e-2, "ribs clear of the header pins")
    free = d.mock_board(dx=0.2)["pcb"]
    report(vol(ribs, free) > 0.02, "ribs stop the board from moving 0.2 mm sideways")
    base = whole
    if power:
        mp = d.mock_power()
        bad = {k: round(vol(p, s), 3) for k, s in mp.items() for p in (base, lid) if vol(p, s) > 1e-3}
        report(not bad, f"breakouts, capacitor and fuse clear of the case {bad or ''}")
        mb = d.mock_board()
        bad = {f"{a}/{b}": 1 for a, x in mp.items() for b, y in {**mb, **mp}.items() if a < b and not {a[0], b[0]} == {a[0]} and vol(x, y) > 1e-3}
        report(not bad, f"parts clear of each other {bad or ''}")
        ant = box(-9 - 15, 9 + 15, board.length + board.antenna_overhang - 6.5, 99, 0, 60)
        bad = [k for k, s in mp.items() if vol(ant, s) > 1e-3]
        report(not bad, f"breakouts, capacitor and fuse at least 15 mm from the antenna, sideways {bad or ''}")
    for k, s in d.mock_plugs().items():
        v = vol(base, s) + vol(lid, s)
        report(v < 1e-3, f"plug reaches the connector: {k} ({v:.3f} mm3 blocked)")
    for dx, dy in ((0, 0), (1, 0), (-1, 0), (0, 1), (0, -1)):
        hit = vol(lid, box(board.button_x + dx - 0.6, board.button_x + dx + 0.6, board.button_y + dy - 0.6, board.button_y + dy + 0.6,
                           d.z_pcb1 + 3.7, d.z_in - 0.5))
        report(hit > 1.4 * 0.9, f"BOOT plunger is over the button when it sits ({dx:+d}, {dy:+d}) mm off")
    pin = box(-board.button_x - 0.5, -board.button_x + 0.5, board.button_y - 0.5, board.button_y + 0.5, d.z_pcb1 + 3, 40)
    report(vol(lid, pin) < 1e-3, "a 1 mm paperclip passes the EN pinhole")
    if power:
        c = ps["passthrough_usb_cover"][0]
        v = vol(c, base) + vol(c, lid)
        report(0 < v < 1.0, f"USB cover presses only on its ribs ({v:.2f} mm3 squeeze)")
        report(all(vol(c, s) < 1e-3 for s in d.mock_board().values()), "USB cover clears the connector")


def check_gauge(board):
    """Turned over and lowered on the component side until its bar rests on the USB shell."""
    d = Design(board, False)
    g = gauge(board).rotate((0, 0, 0), (0, 1, 0), 180).translate((0, 0, d.z_pcb1 + board.usb_h + 1.001))
    bad = [k for k, s in d.mock_board().items() if vol(g, s) > 1e-3]
    report(not bad, f"fit gauge drops over the board and its button caps {bad or ''}")
    edge = g.val().BoundingBox().zmin
    report(edge < d.z_pcb0, f"gauge skirt reaches {d.z_pcb0 - edge:.1f} mm below the PCB edge")


if __name__ == "__main__":
    for bn in sys.argv[1:] or ["30pin", "38pin"]:
        ps = parts(BOARDS[bn])
        for part in ps:
            check_mesh(f"{part}_{bn}")
        check_gauge(BOARDS[bn])
        for power in (False, True):
            check_assembly(BOARDS[bn], power, ps)
    print(f"\n{len(fails)} failed" if fails else "\nall checks passed")
    sys.exit(bool(fails))

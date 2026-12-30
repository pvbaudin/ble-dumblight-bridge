"""Export STL, STEP and 3MF for every part.  python build.py [30pin 38pin nodemcu32s]"""
import sys
from pathlib import Path

import cadquery as cq

from enclosure import on_bed, parts
from params import BOARDS

HERE = Path(__file__).parent

if __name__ == "__main__":
    for name in sys.argv[1:] or ["30pin", "38pin"]:
        for part, (shape, orient) in parts(BOARDS[name]).items():
            w = on_bed(shape, orient)
            for ext in ("stl", "step", "3mf"):
                out = HERE / ext / f"{part}_{name}.{ext}"
                out.parent.mkdir(exist_ok=True)
                kw = {"tolerance": 0.02, "angularTolerance": 0.15} if ext != "step" else {}
                cq.exporters.export(w, str(out), **kw)
            bb = w.val().BoundingBox()
            print(f"{part}_{name}: {bb.xlen:.1f} x {bb.ylen:.1f} x {bb.zlen:.1f} mm, "
                  f"{w.val().Volume() / 1000:.1f} cm3, solids {len(w.solids().vals())}, valid {w.val().isValid()}")

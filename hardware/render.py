"""Render the parts to renders/*.png with VTK (off screen).  python render.py [30pin 38pin]"""
import sys
from pathlib import Path

import cadquery as cq
import vtk
from PIL import Image

from enclosure import Design, box, gauge, on_bed, parts
from params import BOARDS

OUT = Path(__file__).parent / "renders"
SHELL, LID, BOOT = (0.95, 0.91, 0.85), (0.93, 0.62, 0.43), (0.80, 0.36, 0.28)
COL = {"pcb": (.10, .16, .20), "usb": (.78, .8, .82), "buttons": (.85, .85, .85), "module": (.08, .08, .1), "can": (.72, .74, .76),
       "chips": (.15, .15, .17), "headers": (.2, .2, .2), "a_pcb": (.75, .15, .15), "a_shell": (.8, .8, .82),
       "c_pcb": (.10, .30, .62), "c_shell": (.8, .8, .82), "cap": (.15, .25, .45), "fuse": (.92, .72, .15)}


def actor(shape, color, opacity=1.0):
    vs, ts = shape.val().tessellate(0.03, 0.15)
    pts, tri = vtk.vtkPoints(), vtk.vtkCellArray()
    for v in vs:
        pts.InsertNextPoint(v.x, v.y, v.z)
    for t in ts:
        tri.InsertNextCell(3, t)
    pd = vtk.vtkPolyData()
    pd.SetPoints(pts)
    pd.SetPolys(tri)
    n = vtk.vtkPolyDataNormals()
    n.SetInputData(pd)
    n.SetFeatureAngle(25)
    n.SplittingOn()
    m = vtk.vtkPolyDataMapper()
    m.SetInputConnection(n.GetOutputPort())
    m.ScalarVisibilityOff()
    a = vtk.vtkActor()
    a.SetMapper(m)
    p = a.GetProperty()
    p.SetColor(*color)
    p.SetOpacity(opacity)
    p.SetAmbient(0.25)
    p.SetDiffuse(0.75)
    p.SetSpecular(0.12)
    p.SetSpecularPower(20)
    return a


def shot(name, items, direction, zoom=1.0, up=(0, 0, 1), size=(1500, 1100)):
    ren = vtk.vtkRenderer()
    ren.SetBackground(1, 1, 1)
    ren.SetBackground2(.88, .89, .92)
    ren.GradientBackgroundOn()
    for shape, color, *op in items:
        ren.AddActor(actor(shape, color, *op))
    win = vtk.vtkRenderWindow()
    win.SetOffScreenRendering(1)
    win.SetMultiSamples(8)
    win.SetSize(*size)
    win.AddRenderer(ren)
    kit = vtk.vtkLightKit()
    kit.AddLightsToRenderer(ren)
    ssao = vtk.vtkSSAOPass()
    base = vtk.vtkRenderStepsPass()
    ssao.SetRadius(6)
    ssao.SetKernelSize(128)
    ssao.BlurOn()
    ssao.SetDelegatePass(base)
    aa = vtk.vtkSSAAPass()
    aa.SetDelegatePass(ssao)
    ren.SetPass(aa)
    cam = ren.GetActiveCamera()
    cam.SetParallelProjection(False)
    cam.SetViewAngle(22)
    cam.SetFocalPoint(0, 0, 0)
    cam.SetPosition(*direction)
    cam.SetViewUp(*up)
    ren.ResetCamera()
    cam.Zoom(1.25 * zoom)
    ren.ResetCameraClippingRange()
    win.Render()
    f = vtk.vtkWindowToImageFilter()
    f.SetInput(win)
    f.ReadFrontBufferOff()
    w = vtk.vtkPNGWriter()
    w.SetFileName(str(OUT / f"{name}.png"))
    w.SetInputConnection(f.GetOutputPort())
    w.Write()
    im = Image.open(OUT / f"{name}.png").convert("RGB").resize((1200, 880), Image.LANCZOS)
    im.quantize(256, dither=Image.Dither.NONE).save(OUT / f"{name}.png", optimize=True)
    print(name)


if __name__ == "__main__":
    OUT.mkdir(exist_ok=True)
    front, left, back = (0.55, -1, 0.75), (-0.75, -1, 0.7), (0.6, 1, 0.6)
    for bn in sys.argv[1:] or ["30pin", "38pin"]:
        ps = parts(BOARDS[bn])
        for label, power in (("simple", False), ("passthrough", True)):
            d = Design(BOARDS[bn], power)
            base, lid = ps[f"{label}_base"][0], ps[f"{label}_lid"][0]
            guts = {**d.mock_board(), **(d.mock_power() if power else {})}
            mocks = [(s, COL[k]) for k, s in guts.items()]
            cover = [(ps["passthrough_usb_cover"][0], BOOT)] if power else []
            v = left if power else front
            shot(f"{label}_{bn}_closed", [(base, SHELL), (lid, LID)] + cover + mocks, v)
            shot(f"{label}_{bn}_back", [(base, SHELL), (lid, LID)] + mocks, back)
            shot(f"{label}_{bn}_open", [(base, SHELL)] + mocks, (v[0] * .6, -1, 1.5))
            up = lid.translate((0, 0, 34))
            shot(f"{label}_{bn}_exploded",
                 [(base, SHELL), (up, LID)] + [(s.translate((0, 0, 14)), c) for s, c in mocks]
                 + [(s.translate((0, -12, 0)), c) for s, c in cover], (v[0], -1, .55))
            keep = box(0, 90, -40, 90, -5, 60)
            shot(f"{label}_{bn}_section", [(base.intersect(keep), SHELL), (lid.intersect(keep), LID)]
                 + [(s.intersect(keep), c) for s, c in mocks if s.intersect(keep).vals()], (-1, -.25, .25))
            if bn != "30pin":
                continue
            if power:
                keep = box(-60, 40, d.snap_y, 90, -5, 60)
                shot(f"{label}_{bn}_section_snaps", [(base.intersect(keep), SHELL), (lid.intersect(keep), LID)]
                     + [(s.intersect(keep), c) for s, c in mocks if s.intersect(keep).vals()], (0, -1, 0), zoom=1.1)
            shot(f"{label}_{bn}_top", [(base, SHELL), (lid, LID)] + mocks, (0, -0.001, 1), up=(0, 1, 0))
            shot(f"{label}_{bn}_front", [(base, SHELL), (lid, LID)] + mocks, (0, -1, 0.05))
            shot(f"{label}_{bn}_base_empty", [(base, SHELL)], (v[0] * .6, -1, 1.5))
            shot(f"{label}_{bn}_lid_inside", [(on_bed(*ps[f"{label}_lid"]), LID)], (0.5, -1, 1.3))
        shot(f"gauge_{bn}", [(on_bed(*ps["fit_gauge"]), SHELL)], (0.5, -1, 1.1))
        shot(f"cover_{bn}", [(on_bed(*ps["passthrough_usb_cover"]), BOOT)], (0.5, -1, 1.1))

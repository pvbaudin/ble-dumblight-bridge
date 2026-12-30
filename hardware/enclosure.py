"""Geometry of the bridge enclosure. Parts are built in the closed position; see params.py for the coordinates."""
import math

import cadquery as cq

from params import CASE, USB_A, USB_C


def box(x0, x1, y0, y1, z0, z1):
    return cq.Workplane("XY").box(x1 - x0, y1 - y0, z1 - z0, centered=False).translate((x0, y0, z0))


def cyl(x, y, d, z0, z1):
    return cq.Workplane("XY").circle(d / 2).extrude(z1 - z0).translate((x, y, z0))


def rbox(x0, x1, y0, y1, z0, z1, r):
    return box(x0, x1, y0, y1, z0, z1).edges("|Z").fillet(r)


class Design:
    """Shared positions. `power` selects version A (passthrough) or B (simple)."""

    def __init__(self, board, power, case=CASE):
        b, c = board, case
        self.b, self.c, self.power = b, c, power
        half = b.width / 2 + c.side_gap
        self.half = half
        self.z_pcb0 = c.floor + b.header_below + c.pin_gap
        self.z_pcb1 = self.z_pcb0 + b.pcb_t
        self.z_split = self.z_pcb1 + b.usb_h / 2        # all connectors are centred on the seam
        self.z_in = self.z_pcb1 + c.inner_above
        self.z_top = self.z_in + c.top
        self.post_t = 1.6
        # cavity
        self.x1 = half
        self.x0 = -half - (self.post_t + c.bay_w if power else 0)
        self.y0 = -c.front_gap
        self.y_stop = b.length + c.rear_gap
        self.y1 = max(self.y_stop, b.length + b.antenna_overhang + 0.8)
        # breakouts: PCB top so that the connector is centred on the seam
        self.a_x = self.x0 + c.bay_w / 2
        self.a_y = self.y0 + 0.2
        self.a_z = self.z_split - USB_A.shell_h / 2 - USB_A.pcb_t
        self.c_x = self.x0 + 0.3
        self.c_y = self.y1 - 1.6 - USB_C.width / 2
        self.c_z = self.z_split - USB_C.shell_h / 2 - USB_C.pcb_t
        # flexible wall strips: (side, y centre)
        self.snap_y = 22.6
        self.shield_y = b.length + b.antenna_overhang - 25.5 + 0.8   # front edge of the metal can

    # ---- helpers -------------------------------------------------------------------------------------------
    def cavity(self, z0, z1, grow=0.0):
        return rbox(self.x0 - grow, self.x1 + grow, self.y0 - grow, self.y1 + grow, z0, z1, 0.8 + grow)

    def outer(self, z0, z1):
        w = self.c.wall
        return rbox(self.x0 - w, self.x1 + w, self.y0 - w, self.y1 + w, z0, z1, self.c.corner_r)

    def to_c(self, wp):
        """Local USB-C module coordinates (front = -Y) to the left wall (front = -X)."""
        return wp.rotate((0, 0, 0), (0, 0, 1), -90).translate((self.c_x, self.c_y, 0))

    def to_a(self, wp):
        return wp.translate((self.a_x, self.a_y, 0))

    def port(self, size, grow=0.0, y0=-12.0, y1=0.01):
        """Opening centred on x=0 and on the seam, cut along Y."""
        w, h, r = size
        w, h = w + 2 * grow, h + 2 * grow
        return (box(-w / 2, w / 2, y0, y1, self.z_split - h / 2, self.z_split + h / 2)
                .edges("|Y").fillet(min(r + grow, h / 2 - 0.05)))

    def ports(self, grow=0.0):
        out = self.port(self.c.usb_open, grow, y1=self.y0 + 0.01)
        if self.power:
            depth = self.y0 - self.a_y + 0.01
            out = out.union(self.to_a(self.port(USB_A.opening, grow, y1=depth)))
            out = out.union(self.to_c(self.port(USB_C.opening, grow, y1=self.x0 - self.c_x + 0.01)))
        return out

    def port_gaps(self):
        """Full-height gaps in the lip at each opening, so that no slivers are left above it."""
        gap = lambda w: box(-w / 2 - 0.8, w / 2 + 0.8, -12, 1, 0, 60)
        out = gap(self.c.usb_open[0])
        if self.power:
            out = out.union(self.to_a(gap(USB_A.opening[0]))).union(self.to_c(gap(USB_C.opening[0])))
        return out

    def lip_zones(self, z0, z1, grow=0.0):
        """Straight stretches of wall that carry the lip. The corners stay solid."""
        g, m = grow, 6.0
        side = lambda xa, xb: box(xa, xb, self.y0 + m - g, self.y1 - m + g, z0, z1)
        rear = box(self.x0 + m - g, self.x1 - m + g, self.y1 - 0.5, self.y1 + 5, z0, z1)
        return side(self.x0 - 5, self.x0 + 0.5).union(side(self.x1 - 0.5, self.x1 + 5)).union(rear)

    def ridge(self, grow, length):
        """Snap ridge (or, grown, its groove) on both side walls: a 45 degree triangular bar."""
        c, z = self.c, self.z_split + 1.9
        s = c.snap + grow
        out = None
        for side in (-1, 1):
            x = (self.x1 + c.lip_t) if side > 0 else (self.x0 - c.lip_t)
            tri = (cq.Workplane("XZ").polyline([(x - side * 0.3, z - s - 0.3), (x + side * s, z), (x - side * 0.3, z + s + 0.3)])
                   .close().extrude(length / 2, both=True).translate((0, self.snap_y, 0)))
            out = tri if out is None else out.union(tri)
        return out

    # ---- base ----------------------------------------------------------------------------------------------
    def base(self):
        b, c = self.b, self.c
        body = self.outer(0, self.z_split).faces("<Z").edges().chamfer(1.0)
        lip = self.cavity(self.z_split - 0.5, self.z_split + c.lip_h, c.lip_t).intersect(
            self.lip_zones(self.z_split - 0.5, self.z_split + c.lip_h))
        lip = lip.cut(self.port_gaps())
        lip = lip.faces(">Z").edges().chamfer(0.35)
        ridge = self.ridge(0, c.strip_w - 1.0)
        body = body.union(lip).union(ridge).cut(self.cavity(c.floor, self.z_split + 10))

        # flexible strips: a slit on each side and a shallow thumb pad outside
        for side in (-1, 1):
            xi = self.x1 if side > 0 else self.x0
            xo = xi + side * c.wall
            xa, xb = sorted((xi - side * 0.2, xo + side * 0.5))
            for s in (-1, 1):
                y = self.snap_y + s * (c.strip_w / 2 + 0.6)
                body = body.cut(box(xa, xb, y - 0.6, y + 0.6, c.floor + 1.5, self.z_split + 10))
            d, zb, zt = 0.8, c.floor + 1.5, self.z_split - 1.6
            pad = (cq.Workplane("XZ").polyline([(xo + side, zb - d), (xo, zb - d), (xo - side * d, zb),
                                                (xo - side * d, zt - d), (xo, zt), (xo + side, zt)])
                   .close().extrude(c.strip_w / 2, both=True).translate((0, self.snap_y, 0)))
            body = body.cut(pad)

        # air inlets
        zv0, zv1 = c.floor + 1.5, c.floor + 8.0
        ys = [self.snap_y + s * (c.strip_w / 2 + 0.6 + 4.0 * k) for s in (-1, 1) for k in (1, 2)]
        for y in ys:
            body = body.cut(box(self.x1 - 0.2, self.x1 + 5, y - 0.8, y + 0.8, zv0, zv1))
        for k in range(-3, 4):
            body = body.cut(box(k * 3.6 - 0.8, k * 3.6 + 0.8, self.y1 - 0.2, self.y1 + 5, zv0, zv1))

        # two rails under the PCB, just inside the header strips
        rail = b.row_x - 1.27 - 1.2
        for s in (-1, 1):
            xa, xb = sorted((s * rail, s * (rail - 2.0)))
            body = body.union(box(xa, xb, 1.5, b.length - 1.5, c.floor - 0.1, self.z_pcb0))
        # end stops when the module hangs over the end of the PCB
        if self.y1 > self.y_stop + 0.01:
            for s in (-1, 1):
                xa, xb = sorted((s * 10.3, s * (self.half + (0.3 if s > 0 or not self.power else self.post_t))))
                body = body.union(box(xa, xb, self.y_stop, self.y1 + 0.3, c.floor - 0.1, self.z_pcb1 + 0.6))
        if self.power:
            body = body.union(self.power_bay())
        if c.grip is not None:
            body = body.union(self.ribs())
        return body.cut(self.ports())

    def ribs(self):
        """Thin V ribs that take up the play around the PCB. Their tips give way for a board that is a little larger."""
        c = self.c
        z0, z1, zt = c.floor - 0.1, self.z_pcb0 + 0.6, self.z_pcb1 + 0.6  # not above the posts

        def rib(h):  # on a wall at y=0, tip towards -Y, tapered at the top so that the board finds its way in
            v = (cq.Workplane("XY").polyline([(-0.8, 0.3), (-0.8, 0), (-0.15, -h), (0.15, -h), (0.8, 0), (0.8, 0.3)])
                 .close().extrude(zt - z0).translate((0, 0, z0)))
            taper = (cq.Workplane("YZ").polyline([(-h - 1, z1), (-h, z1), (0, zt), (0, zt + 1), (-h - 1, zt + 1)])
                     .close().extrude(2, both=True))
            # and undercut at 45 degrees: on some boards the header strips reach the edge of the PCB
            zb = self.z_pcb0
            under = (cq.Workplane("YZ").polyline([(-h - 1, z0 - 1), (0, z0 - 1), (0, zb - h), (-h, zb), (-h - 1, zb)])
                     .close().extrude(2, both=True))
            return v.cut(taper).cut(under)

        side, out = rib(c.side_gap + c.grip), None
        for s in (-1, 1):
            for y in (4.5, 43.5):  # clear of the flexible strips; version A has its posts here
                r = side.rotate((0, 0, 0), (0, 0, 1), -90 * s).translate((s * self.half, y, 0))
                out = r if out is None else out.union(r)
            # leaves 0.1 mm lengthwise for a nominal board
            out = out.union(rib(c.rear_gap + c.front_gap - 0.1).translate((s * 12.4, self.y_stop, 0)))
        return out

    def cradle(self, m, z_pcb, back):
        """Supports for a breakout, in its local coordinates."""
        f = self.c.floor - 0.1
        out = None
        add = lambda o, p: p if o is None else o.union(p)
        for x, y in m.holes:
            out = add(out, cyl(x, y, 5.6, f, z_pcb))
            out = out.union(cyl(x, y, m.peg_d, z_pcb - 0.1, z_pcb + m.pcb_t + 0.5).faces(">Z").edges().chamfer(0.4))
        for x, y in m.pads:
            out = add(out, box(x - 0.9, x + 0.9, y - 1.6, y + 1.6, f, z_pcb))
        for x in m.stops:
            y = m.depth + 0.3
            out = out.union(box(x - 1.9, x + 1.9, y, y + back, f, z_pcb + m.pcb_t + 0.4))
        return out

    def power_bay(self):
        c = self.c
        f = c.floor - 0.1
        out = self.to_a(self.cradle(USB_A, self.a_z, 3.0)).union(self.to_c(self.cradle(USB_C, self.c_z, 3.5)))
        # posts that keep the ESP32 board in place on the bay side; wires pass between them
        xa, xb = -self.half - self.post_t, -self.half
        for y0, y1 in ((self.y0 - 0.2, 7.0), (40.0, self.y_stop - 0.5)):
            out = out.union(box(xa, xb, y0, y1, f, self.z_pcb1 + 0.6))
        # saddle for the capacitor, and an anchor for a 2.5 mm cable tie
        x, y0, y1 = self.cap_pos()
        for s in (-1, 1):
            xs = x + s * 4.9
            out = out.union(box(xs - 0.7, xs + 0.7, y0 + 1.5, y1 - 1.5, f, c.floor + 5.0))
        ax, ay = -self.half - 5.4, 43.0
        tie = box(ax - 4, ax + 4, ay, ay + 2.4, f, c.floor + 5.0).cut(
            box(ax - 0.95, ax + 0.95, ay - 1, ay + 4, c.floor + 0.8, c.floor + 4.0))
        return out.union(tie)

    def cap_pos(self):
        x = self.a_x + 5.2
        return x, 23.8, 35.8

    # ---- lid -----------------------------------------------------------------------------------------------
    def lid(self):
        b, c = self.b, self.c
        body = self.outer(self.z_split, self.z_top)
        body = body.faces(">Z").edges().chamfer(2.0)
        lower = [e for e in body.edges().vals() if abs(e.BoundingBox().zmin - (self.z_top - 2)) < 1e-3
                 and e.BoundingBox().zlen < 1e-3]
        body = body.newObject(lower).fillet(2.4)
        body = body.cut(self.cavity(self.z_split - 1, self.z_in))
        zl = self.z_split + c.lip_h + 0.25
        rabbet = self.cavity(self.z_split - 1, zl, c.lip_t + c.lip_gap).intersect(self.lip_zones(self.z_split - 1, zl, 0.4))
        body = body.cut(rabbet).cut(self.ridge(0.1, c.strip_w + 0.6)).cut(self.ports())

        # feet over the module can and the USB shell
        zf = self.z_pcb1 + b.module_h + c.can_gap
        for s in (-1, 1):
            body = body.union(box(s * 6 - 1.5, s * 6 + 1.5, self.shield_y + 4, self.shield_y + 9, zf, self.z_in + 0.1))
        zf = self.z_pcb1 + b.usb_h + c.clamp_gap
        body = body.union(box(-2.5, 2.5, 1.2, 4.0, zf, self.z_in + 0.1))
        if self.power:
            zf = self.c_z + USB_C.pcb_t + USB_C.shell_h + c.clamp_gap
            body = body.union(self.to_c(box(-2.5, 2.5, 1.5, 5.5, zf, self.z_in + 0.1)))

        # BOOT: a flexible tongue with a plunger
        bx, by, w, root = b.button_x, b.button_y, 5.6, 15.2
        slit, y0 = 0.8, by - 2.8
        cut = box(bx - w / 2 - slit, bx + w / 2 + slit, y0 - slit, root, self.z_in - 1, self.z_top + 1).cut(
            box(bx - w / 2, bx + w / 2, y0, root + 1, self.z_in - 2, self.z_top + 2))
        thin = box(bx - w / 2 - slit, bx + w / 2 + slit, y0 - slit, root, self.z_in - 1, self.z_top - 1.0)
        plunger = cyl(bx, by, 4.6, self.z_pcb1 + 3.5 + 0.3, self.z_top - 0.9)
        dot = cq.Workplane("XY").circle(1.7).circle(0.9).extrude(1).translate((bx, by, self.z_top - 0.4))
        body = body.cut(thin).cut(cut).union(plunger).cut(dot)
        # EN: a pinhole
        body = body.cut(cyl(-bx, by, 2.0, self.z_in - 1, self.z_top + 1))

        body = body.cut(self.sun())
        # thin window over the usual LED position
        return body.cut(box(b.led_x - 3, b.led_x + 3, b.led_y - 2.5, b.led_y + 2.5, self.z_in - 1, self.z_top - 0.6))

    def sun(self):
        """Half sun over a horizon, cut into bars: the air outlet, above the regulator."""
        zc = (self.z_in - 1, self.z_top + 1)
        y0, r = 17.2, 10.5
        out = None
        for lo, hi in ((0.6, 2.4), (3.9, 5.4), (6.9, 8.1)):
            half = math.sqrt(r * r - hi * hi)
            s = box(-half, half, y0 + lo, y0 + hi, *zc).edges("|Z").fillet((hi - lo) / 2 - 0.01)
            out = s if out is None else out.union(s)
        for dy, half in ((-3.2, 3.1), (-5.6, 2.2), (-7.8, 1.4)):       # reflection on the water
            half = min(half, self.b.button_x - 4.8)      # keep a rib beside the BOOT tongue
            out = out.union(box(-half, half, y0 + dy - 0.6, y0 + dy + 0.6, *zc).edges("|Z").fillet(0.59))
        arc = (cq.Workplane("XY").circle(r + 1.7).circle(r + 0.9).extrude(2).translate((0, y0, self.z_top - 0.4))
               .intersect(box(-20, 20, y0 + 0.6, y0 + 20, 0, 99)))
        out = out.union(arc)
        if self.power:           # carry the horizon and two ripples across the power bay
            for dy, xa, xb in ((1.0, -38, -14.5), (-3.2, -33, -17), (-7.4, -28.5, -20)):
                out = out.union(box(xa, xb, y0 + dy - 0.4, y0 + dy + 0.4, self.z_top - 0.4, self.z_top + 1))
        return out

    # ---- small parts ---------------------------------------------------------------------------------------
    def cover(self):
        """Push-in cover for the micro-USB opening of version A."""
        w, h, r = self.c.usb_open
        y_out = self.y0 - self.c.wall
        plate = self.port((w, h, r), 1.6, y0=y_out - 1.6, y1=y_out).faces("<Y").edges().chamfer(0.4)
        ring = self.port((w, h, r), -0.12, y0=y_out - 0.1, y1=self.y0 - 0.2)
        hole = self.port((8.7, 4.6, 1.0), 0, y0=y_out, y1=5)
        nubs = None
        for s in (-1, 1):
            n = cyl(s * (w / 2 - 0.12), 0, 0.5, 0, 2.4).rotate((0, 0, 0), (1, 0, 0), 90).translate((0, self.y0 - 0.2, self.z_split))
            nubs = n if nubs is None else nubs.union(n)
        bang = (box(-0.6, 0.6, y_out - 2, y_out - 1.1, self.z_split - 1.2, self.z_split + 3.6)
                .union(box(-0.6, 0.6, y_out - 2, y_out - 1.1, self.z_split - 3.6, self.z_split - 2.2)))
        nail = box(-3, 3, y_out - 0.7, y_out + 0.01, self.z_split - 9, self.z_split - 5)
        return plate.union(ring).union(nubs).cut(hole).cut(bang).cut(nail)

    # ---- mock-ups for checks and pictures ------------------------------------------------------------------
    def mock_board(self, dw=0.0, dl=0.0, dy=0.0, dx=0.0):
        b = self.b
        z0, z1 = self.z_pcb0, self.z_pcb1
        w, l = b.width + dw, b.length + dl
        p = {"pcb": rbox(-w / 2, w / 2, 0, l, z0, z1, 1.6)}
        p["usb"] = box(-b.usb_w / 2, b.usb_w / 2, -b.usb_overhang, 4.7, z1, z1 + b.usb_h)
        p["buttons"] = None
        for s in (-1, 1):
            x = s * b.button_x
            t = box(x - 1.5, x + 1.5, b.button_y - 2, b.button_y + 2, z1, z1 + b.button_h - 0.7).union(
                cyl(x, b.button_y, 1.8, z1, z1 + b.button_h))
            p["buttons"] = t if p["buttons"] is None else p["buttons"].union(t)
        ym = l + b.antenna_overhang
        p["module"] = box(-9, 9, ym - 25.5, ym, z1, z1 + 0.8)
        p["can"] = box(-8, 8, ym - 24.7, ym - 7.2, z1 + 0.8, z1 + b.module_h)
        p["chips"] = box(-3.2, 3.2, 15.5, 22, z1, z1 + 1.8).union(box(-2.5, 2.5, 7.8, 12.8, z1, z1 + 0.9))
        hd = None
        for s in (-1, 1):
            t = box(s * b.row_x - 1.25, s * b.row_x + 1.25, b.pin_y0 - 1.25, b.pin_y1 + min(dl, 0) + 1.25, z0 - 2.5, z0)
            t = t.union(box(s * b.row_x - 0.32, s * b.row_x + 0.32, b.pin_y0 - 0.32, b.pin_y1 + min(dl, 0) + 0.32, z0 - b.header_below, z1 + 1.5))
            hd = t if hd is None else hd.union(t)
        p["headers"] = hd
        return {k: v.translate((dx, dy, 0)) for k, v in p.items()}

    def mock_power(self):
        def mod(m, z):
            pcb = box(-m.width / 2, m.width / 2, 0, m.depth, z, z + m.pcb_t)
            for x, y in m.holes:
                pcb = pcb.cut(cyl(x, y, m.peg_d + 0.4, z - 1, z + 5))
            sh = box(-m.shell_w / 2, m.shell_w / 2, -m.protrude, m.shell_d - m.protrude, z + m.pcb_t, z + m.pcb_t + m.shell_h)
            return pcb, sh
        ap, ash = mod(USB_A, self.a_z)
        cp, csh = mod(USB_C, self.c_z)
        x, y0, y1 = self.cap_pos()
        z = self.c.floor + 4.1
        cap = cq.Workplane("XZ").circle(4).extrude(-(y1 - y0)).translate((x, y0, z))
        fz = self.c.floor + 1.5      # the fuse hangs on its leads under the USB-A board
        fuse = box(self.a_x - 5.7, self.a_x + 5.7, 1.5, 19.8, fz, fz + 3)
        return {"a_pcb": self.to_a(ap), "a_shell": self.to_a(ash), "c_pcb": self.to_c(cp), "c_shell": self.to_c(csh),
                "cap": cap, "fuse": fuse}

    def mock_plugs(self):
        """Space swept by the plug overmoulds up to the face of each connector: 11 x 7, 12.35 x 6.5, and for
        USB-A 16 x 8 held at the socket face, which is flush with the outside of the case."""
        o = {"micro": self.port((11, 7, 1.5), y0=-25, y1=-self.b.usb_overhang - 0.1)}
        if self.power:
            o["usb_a"] = self.to_a(self.port((16, 8, 1), y0=-28, y1=-USB_A.protrude - 0.3))
            o["usb_c"] = self.to_c(self.port((12.35, 6.5, 2.5), y0=-28, y1=-USB_C.protrude - 0.1))
        return o


def gauge(board, case=CASE):
    """Frame that drops over the component side of the board. Built as printed: the crossbar is on the bed."""
    b, c = board, case
    hw, t, h, bar = b.width / 2 + c.side_gap, 1.6, 6.0, 1.0
    y0, ys = -c.front_gap, b.length + c.rear_gap
    ye = max(ys, b.length + b.antenna_overhang + 0.8)
    g = rbox(-hw - t, hw + t, y0 - t, ye + t, 0, h, 2.5)
    g = g.cut(rbox(-hw, hw, y0, ys, -1, h + 1, 1.0))
    if ye > ys + 0.01:
        g = g.cut(box(-10.3, 10.3, ys - 1, ye, -1, h + 1))
        for s in (-1, 1):      # hollow the corners beside the overhanging module
            xa, xb = sorted((s * (10.3 + t), s * hw))
            g = g.cut(box(xa, xb, ys + t, ye, -1, h + 1))
    w = c.usb_open[0]
    g = g.cut(box(-w / 2, w / 2, y0 - t - 1, y0 + 0.01, bar, h + 1))
    g = g.union(box(-hw - 0.2, hw + 0.2, y0 - t, b.button_y + 3.6, 0, bar))
    for s in (-1, 1):
        g = g.cut(cyl(s * b.button_x, b.button_y, 4.6, -1, bar + 1))
    # centre mark, pointing at the middle of the USB connector
    g = g.cut(cq.Workplane("XY").polyline([(-1.2, y0 - t - 1), (0, y0 + 1.2), (1.2, y0 - t - 1)]).close().extrude(5).translate((0, 0, -1)))
    # tab: as long as the room for the pins, as wide as the opening is high
    tl, tw = b.header_below + c.pin_gap, c.usb_open[1]
    g = g.union(box(hw + t - 0.1, hw + t + tl, 24, 24 + tw, 0, 1.2))
    return g


def parts(board):
    """name -> (closed-position shape, function that lays it on the print bed)."""
    s, p = Design(board, False), Design(board, True)
    flip = lambda w: w.rotate((0, 0, 0), (1, 0, 0), 180)
    stand = lambda w: w.rotate((0, 0, 0), (1, 0, 0), 90)       # outer face of the cover down
    same = lambda w: w
    return {
        "simple_base": (s.base(), same), "simple_lid": (s.lid(), flip),
        "passthrough_base": (p.base(), same), "passthrough_lid": (p.lid(), flip),
        "passthrough_usb_cover": (p.cover(), stand), "fit_gauge": (gauge(board), same),
    }


def on_bed(shape, orient):
    w = orient(shape)
    bb = w.val().BoundingBox()
    return w.translate((-(bb.xmin + bb.xmax) / 2, -(bb.ymin + bb.ymax) / 2, -bb.zmin))

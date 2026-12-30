"""Every dimension that you may want to change, in millimetres.

Board coordinates, also used for the closed case: the origin is the middle of the PCB edge that carries the
micro-USB connector, +Y runs towards the antenna, +Z is the component side. With the USB end towards you and the
components up, EN is on the left (-X) and BOOT on the right (+X). VIN/5V is on the left, at the USB end.

"SOURCED" means published (see README.md, Sources). "ASSUMED" means typical, not confirmed: measure it.
"""
from dataclasses import dataclass


@dataclass(frozen=True)
class Board:
    name: str
    length: float            # PCB, USB edge to antenna edge
    width: float
    antenna_overhang: float  # how far the module sticks out past the PCB (negative: it stops short)
    button_x: float          # BOOT at +button_x, EN at -button_x
    button_y: float
    row_x: float             # pin rows at +-row_x
    pin_y0: float            # first and last pin
    pin_y1: float
    led_x: float
    led_y: float
    pcb_t: float = 1.6       # ASSUMED, the usual thickness
    usb_w: float = 7.5       # SOURCED (drawings), shell body
    usb_h: float = 2.8       # ASSUMED, 2.5 to 3.1 between connector makers
    usb_overhang: float = 1.0  # SOURCED (scaled from drawings), about 1 mm on both boards
    button_h: float = 2.5    # ASSUMED, height above the PCB; the flexible button accepts about 1.7 to 3.5
    module_h: float = 3.1    # SOURCED (ESP32-WROOM-32 datasheet)
    header_below: float = 8.5  # ASSUMED, 2.5 plastic + 6 pin. Do not go lower: the snaps need the wall height.


BOARDS = {
    # DOIT ESP32 DevKit V1. Published outlines run from 51.4 x 28.0 to 51.8 x 28.5; one maker measured about 51 x 29.
    "30pin": Board("30pin", 51.6, 28.3, -0.9, 8.1, 3.1, 12.7, 10.3, 45.86, -7.2, 13.5),
    # Espressif ESP32-DevKitC V4 and the 38-pin copies of it (rows 25.4 apart).
    "38pin": Board("38pin", 48.26, 27.94, 6.04, 8.0, 3.84, 12.7, 1.29, 47.01, -7.8, 13.1),
    # Narrow 38-pin NodeMCU-32S (rows 22.86 apart). Outline SOURCED, everything else ASSUMED. Not exported by default.
    "nodemcu32s": Board("nodemcu32s", 48.26, 25.4, 6.04, 7.2, 3.84, 11.43, 1.29, 47.01, -6.8, 13.1),
}


@dataclass(frozen=True)
class Module:
    """A breakout with a connector on its front edge. Local origin: middle of the front edge, +Y into the case."""
    width: float
    depth: float
    shell_w: float
    shell_h: float      # height of the connector above the PCB
    shell_d: float      # depth of the connector, front to back
    protrude: float     # how far the connector sticks out past the PCB
    holes: tuple        # (x, y) of the mounting holes; () if there are none
    peg_d: float        # printed peg, a little under the hole diameter
    pads: tuple         # (x, y) of extra supports without a peg
    stops: tuple        # x of the end stops behind the PCB
    opening: tuple      # (width, height, corner radius) of the opening in the wall
    pcb_t: float = 1.6


# SparkFun BOB-12700. PCB, holes and connector outline SOURCED from its board file; shell height ASSUMED.
USB_A = Module(25.4, 20.32, 13.2, 7.0, 14.3, 2.7,
               ((-10.16, 2.54), (10.16, 2.54), (-10.16, 17.78), (10.16, 17.78)), 2.9, (), (-10.4, 10.4),
               (15.4, 7.8, 1.0))
# Adafruit 4090. PCB and holes SOURCED from its board file; shell width and height ASSUMED (about 9 x 3.3).
USB_C = Module(20.32, 13.97, 9.0, 3.3, 7.4, 0.2,
               ((-7.62, 2.54), (7.62, 2.54)), 2.1, ((-9.4, 7.0), (9.4, 7.0)), (-6.0, 1.0),
               (13.2, 7.4, 3.0))


@dataclass(frozen=True)
class Case:
    wall: float = 2.8
    floor: float = 2.2
    top: float = 2.4
    corner_r: float = 7.0
    side_gap: float = 0.45     # each side of the PCB; accepts boards about 0.8 wider than nominal. The ribs fill it
    front_gap: float = 0.5     # PCB edge to front wall
    rear_gap: float = 0.6      # PCB edge to end stop
    pin_gap: float = 1.0       # under the header pins
    inner_above: float = 5.5   # PCB top to the inside of the lid
    clamp_gap: float = 0.4     # lid feet stop this far above the USB shells
    can_gap: float = 0.15      # the same above the module, whose height is known
    grip: float = 0.05         # ribs press this far into a nominal board, each side; more is tighter, None for no ribs
    usb_open: tuple = (12.0, 8.0, 2.0)  # micro-USB opening; common overmoulds are about 11 x 7
    lip_t: float = 1.2
    lip_h: float = 3.3
    lip_gap: float = 0.15      # raise to 0.2 or 0.25 if the lid is too tight
    snap: float = 0.55         # ridge height; real engagement is snap - lip_gap
    strip_w: float = 12.0      # width of the flexible part of the wall
    bay_w: float = 26.6        # inside width of the power bay, version A


CASE = Case()

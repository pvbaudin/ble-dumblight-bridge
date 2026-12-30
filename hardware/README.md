# Printed case for the ESP32 bridge

Two versions of a small snap-together case:

- **A, passthrough** (63 x 58 x 21 mm): one USB-C supply feeds both the lamp and the bridge. The lamp's USB-A plug goes into the case. Needs soldering.
- **B, simple** (35 x 58 x 21 mm): only the board's own micro-USB port is exposed. No soldering, no screws.

| A, passthrough | B, simple |
|---|---|
| ![A closed](renders/passthrough_30pin_closed.png) | ![B closed](renders/simple_30pin_closed.png) |
| ![A open](renders/passthrough_30pin_open.png) | ![B open](renders/simple_30pin_open.png) |

**One simple case has been printed so far**, for a 30-pin board: it fits well, a little loose. The ribs that hold the board tighter were added after that and have not been printed. Version A has not been built. Print the fit gauge first.

## 1. Find out which board you have

Count the pins on one long side: 15 means `30pin`, 19 means `38pin`. File names end in the board name.

Hold the board with the USB connector towards you and the components up. EN should be on the left and BOOT on the right. If they are the other way round, stop: the BOOT button of the lid would press EN.

Some 38-pin boards (NodeMCU-32S) are only about 25.4 mm wide. Those need their own build: `python build.py nodemcu32s`. Most positions in that preset are guesses, so measure first.

## 2. Print the fit gauge

`stl/fit_gauge_30pin.stl` or `stl/fit_gauge_38pin.stl`. About 2 g; I estimate 7 to 12 minutes, not sliced.

![gauge](renders/gauge_30pin.png)

Turn it over and lower it onto the component side, with the notched end at the USB connector.

1. The frame should drop around the board with a little play (up to about 1 mm). Too tight, or more play than that: change `width` or `length`.
2. The V mark should point at the middle of the USB connector.
3. Each button cap should show inside its hole. If not, change `button_x` or `button_y`.
4. Your cable's plug should pass through the notch. The notch is as wide as the opening in the case (12 mm).
5. The side tab is a ruler. Its length, measured from the frame, is the room under the board (9.5 mm): the header pins must be shorter. Its width is the height of the micro-USB opening (8 mm): the plug must be thinner.

## 3. Measure these before printing a case

| What | Design value | Parameter |
|---|---|---|
| Board length and width | 51.6 x 28.3 (30-pin), 48.26 x 27.94 (38-pin) | `length`, `width` |
| Bottom of the board to the pin tips | 8.5 | `header_below` |
| Height of the button cap above the board | 2.5, works from about 1.7 to 3.5 | `button_h` |
| Height of the USB shell above the board | 2.8, works up to 3.1 | `usb_h` |
| Version A: height of the USB-A socket above its board | 7.0 | `USB_A.shell_h` |
| Version A: height of the USB-C socket above its board | 3.3 | `USB_C.shell_h` |
| Version A: the lamp's current (section 5) | must be 1.5 A or less | |

The case accepts boards about 0.8 mm wider and 0.5 mm longer than the design value. Six thin ribs in the base take up the
play and press lightly on the edges of the board; their tips give way for a larger board. If yours is still loose, raise
`grip` in `params.py` by 0.1; if it is too tight, lower it or shave the ribs with a knife. The case does not use the
board's screw holes: their positions differ between copies, and pins would need clearance as well.

## 4. What to print

| Version | Files | Plastic, if solid |
|---|---|---|
| B | `simple_base`, `simple_lid` | 17 cm3, about 21 g |
| A | `passthrough_base`, `passthrough_lid`, `passthrough_usb_cover` | 29 cm3, about 36 g |

The files already lie in print orientation: base floor down, lid top face down, cover outer face down.

- 0.4 mm nozzle, 0.2 mm layers, 3 walls, 20 to 30 % infill, **no supports**, no brim if your bed holds well.
- PETG is the better choice because of the snaps, the flexible button and the warmth. PLA should work.
- Turn on elephant-foot compensation (0.1 to 0.2 mm). The slots around the BOOT button are on the first layer and must not fuse.
- Light colours let the board's LED show through a thin patch next to the BOOT button. LED positions vary, so it may not line up; light also shows through the sun-shaped vents. No metallic or carbon-filled filament: it can block radio.

If the lid is too tight or too loose, change `lip_gap` or `snap` and reprint only the lid.

## 5. Version A: electrical design

![wiring](wiring.svg)

The supply feeds the lamp and the board side by side. The lamp's current does not pass through the ESP32 board: its micro-USB path has a small diode and thin traces.

### First, measure the lamp

Put a USB power meter between the lamp and its present supply. Read the current at full white, full brightness. Comparable lamps are advertised at 3 to 6 W (0.6 to 1.2 A) and some claims go to 2 A, but those are sellers' numbers.

**If yours draws more than 1.5 A, do not build version A as drawn.** 1.5 A is the usual rating of a USB-A socket.

### Parts

| Part | Suggested | Notes |
|---|---|---|
| USB-C input | Adafruit 4090 breakout | Has the two 5.1 k CC resistors. Without them a C-to-C supply gives no power |
| USB-A socket | SparkFun BOB-12700 breakout | Others: change `USB_A` in `params.py` |
| F1 | Littelfuse RUEF250 polyfuse | 2.5 A hold, 5 A trip, about 11.4 x 18.3 x 3 mm. Holds less when warm |
| D1 | 1N5819 Schottky diode | Feeds only the ESP32 board |
| C1 | 470 uF, 10 V or more, low ESR, up to 8 x 12 mm | Absorbs lamp switching steps |
| Wire | 20 AWG (0.5 mm2) for the lamp path, 24 AWG for the board | 22 AWG is the minimum for the lamp path |
| Other | Heat-shrink, one 2.5 mm cable tie | |
| Supply | 5 V, 3 A USB-C, from a known brand | |

### Why it is built this way

- **D1** keeps the micro-USB port from ever powering the lamp. Without it, a computer plugged into micro-USB would feed the lamp through the board's small diode. It costs about 0.3 to 0.4 V, similar to the board's own USB diode.
- **Back-feeding the computer.** The DOIT and Espressif schematics both show a diode from micro-USB to VIN/5V, which blocks current towards the computer. Clones may leave it out. Espressif also says to use only one power source at a time. So the rule is: **unplug USB-C and the lamp before you plug in micro-USB.** The cover with the "!" is there as the reminder. Normal updates go over Wi-Fi, so you should rarely need the port.
- **F1** guards against a wiring short. It is slow, and many supplies will switch off before it trips. A tripped polyfuse gets hot enough to soften PLA: unplug, find the fault, and let it cool. Keep it hanging on its leads, not touching plastic.
- **D+ and D-** on the USB-A board are joined to each other and to nothing else. This is the "dedicated charger" sign that some devices look for before drawing more than 0.5 A. If the lamp works without it, you can leave them open. Never connect them to the USB-C board.
- **C1** is larger than USB allows on a computer port. Use a charger, not a computer, as the supply.

### Connections

| From | To | Wire |
|---|---|---|
| USB-C `VBUS` | F1, then USB-A `VCC` | 20 AWG |
| USB-C `GND` | USB-A `GND` | 20 AWG |
| C1 plus / minus (stripe) | after F1 / `GND` | leads |
| after F1 | D1, stripe towards the board, then board `VIN` or `5V` | 24 AWG |
| USB-A `GND` | board `GND` | 24 AWG |

Where to solder on the ESP32 board (USB end towards you, components up):

- **30-pin:** left row. `VIN` is the pin nearest the USB end, `GND` is next to it.
- **38-pin:** left row. `5V` is nearest the USB end. The pin next to it is `CMD`, **not ground**. `GND` is the 6th pin from the USB end. Trust the printed labels over this list.

Solder to the pins under the board, close to the plastic strip, and cover with heat-shrink.

### Assembly and checks

Do not connect the lamp or a computer until step 7.

1. Solder the two breakouts, F1, C1 and D1 outside the case, with enough wire to lay it flat. Do not fit the pin headers that come with the breakouts. Leave the ESP32 board disconnected.
2. Unpowered, multimeter on continuity: `VBUS` to `GND` must not stay at zero (a short beep while C1 charges is fine). USB-A `VCC` to `GND` the same.
3. Plug in USB-C. On DC volts, measure at the USB-A board: `VCC` against `GND` must read **+4.75 to +5.25 V**. A minus sign means reversed wires. Measure the end of the D1 wire too: positive, slightly lower.
4. Unplug, and wait until the voltage has fallen below 0.5 V. Solder the two wires to the ESP32 board, then check `VIN` to `GND` for a short.
5. Optional test for the board's own diode: with everything unplugged, set the meter to diode mode, red on `VIN`, black on the `VBUS` contact of the micro-USB connector. "OL" is right. About 0 V means there is no diode, and then the two supplies must never be connected together.
6. Plug in USB-C. The board should start. `VIN` should read about 4.5 V or more while Wi-Fi is active. If the bridge restarts by itself, use a better supply or cable first.
7. Unplug. Press the USB-A board onto its four pegs and the USB-C board onto its two pegs. F1 sits under the USB-A board, C1 lies in the saddle. Tie the wires to the anchor by the back wall, away from the antenna, and leave slack.
8. Lower the ESP32 board onto its rails, USB end first. Press the lid down until both sides click.
9. Plug in the lamp, then the supply. After 10 minutes at full brightness, feel the plugs and the case. Warm is fine; if anything is too hot to hold, unplug and find out why.

Strain relief: the sockets sit in the base against pegs and end stops, so plugging and pulling does not load the solder joints.

## 6. Version B: assembly

Lower the board onto the rails, USB end first, and press the lid down until both sides click. If the board rattles, stick a 1 mm foam pad under the two lid feet over the metal can.

## 7. Use

- **BOOT:** press the marked tongue on the lid. 3 seconds reopens Wi-Fi setup, 10 seconds is a factory reset.
- **EN (restart):** the small round hole. Use a straightened paperclip, gently.
- **Opening the case:** squeeze the two thumb pads on the sides and lift the lid.
- Keep metal at least 15 mm from the back end, where the antenna is. Keep the vents clear.

## 8. Changing and rebuilding

All dimensions are in `params.py`, with a note on which are published and which are assumed.

```sh
cd hardware
python3.12 -m venv .venv && .venv/bin/pip install -r requirements.txt
.venv/bin/python build.py 30pin     # stl/, step/, 3mf/
.venv/bin/python check.py 30pin     # must end with "all checks passed"
.venv/bin/python render.py 30pin    # renders/
```

- No header pins, or pins pointing up: leave `header_below` as it is. The rails still hold the board, and the snaps need the wall height. Raise it if your pins are longer.
- Bigger cable plug: `usb_open`.
- Another USB-A or USB-C breakout: edit `USB_A` or `USB_C` (size, hole positions, connector height, opening). With no holes, use `()`, add support points in `pads`, and run the checks.

`check.py` tests, for each board: closed meshes in one piece; no wall under 0.78 mm in any 0.2 mm layer; no unsupported reach over 1 mm; fit on a 180 mm bed; no overlap of lid, base, board and modules, also with a board that is wider, longer, shorter or shifted; that the snaps engage; that the ribs hold the board without squeezing it hard; that common plug bodies reach the connectors (micro-USB 11 x 7, USB-C 12.35 x 6.5, USB-A 16 x 8 mm); that the BOOT plunger still covers a button 1 mm out of place; and that the breakouts, fuse and capacitor stay 15 mm to the side of the antenna. It does not test strength, snap force, heat or radio range.

## 9. Sources, and where they disagree

**30-pin DOIT DevKit V1.** No official drawing found.
- Outline: 28.2 x 51.8 (calipers) and 28.3 x 51.5 (seller), [Fritzing forum](https://forum.fritzing.org/t/doit-esp32-devkit-v1/6158); 28.33 x 51.45, [espboards.dev](https://www.espboards.dev/esp32/esp32doit-devkit-v1/); 28.5 x 51.4, [tinkered.ai](https://tinkered.ai/components/esp32-devkit-v1); 28 x 51.5, [KiCad footprint](https://github.com/tyme2tb/doit-esp32-devkit-v1). A [MakerWorld model](https://makerworld.com/models/872660) is reported to list about 51 x 29; I saw that only in a search result.
- Buttons: 8.2 mm to the side and 3.5 mm from the USB edge on the [drawing at mischianti.org](https://mischianti.org/doit-esp32-dev-kit-v1-high-resolution-pinout-and-specs/), 7.6 and 2.6 in the KiCad footprint. I used 8.1 and 3.1.
- Pin rows 25.4 mm apart, first pin about 10.3 mm from the USB edge. Corner holes are given as 2.8 to 3 mm; the case ignores them.
- The LED position differs between the drawing and the photo on the same page.
- Schematic, with the SS14 diode from USB to VIN: [mischianti.org](https://mischianti.org/wp-content/uploads/2024/11/DOIT-ESP32-DevKit-V1-schematics.pdf).

**38-pin.**
- Outline 48.26 x 27.94, antenna 6.04 past the end, rows 25.4 apart: [Espressif drawing](https://dl.espressif.com/dl/schematics/esp32_devkitc_v4_dimensions.pdf). Button and LED positions are scaled from the same drawing.
- Diode from USB to 5V: [Espressif schematic](https://dl.espressif.com/dl/schematics/esp32_devkitc_v4_sch.pdf). One power source at a time: [Espressif guide](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32/esp32-devkitc/user_guide.html).
- Clones: also 48.26 x 27.94, [espboards.dev](https://www.espboards.dev/esp32/esp32-38pin-devkit-generic/). NodeMCU-32S is listed at 48.26 x 25.4 with narrower rows, [espboards.dev](https://www.espboards.dev/esp32/nodemcu-32s/).

**Breakouts.**
- Adafruit 4090, 20.32 x 13.97, holes 15.24 apart: [board file](https://github.com/adafruit/Adafruit-USB-C-Downstream-Breakout).
- SparkFun BOB-12700, 25.4 x 20.32, holes 20.32 x 15.24 apart, socket sticks out about 2.7: [board file and drawing](https://github.com/sparkfun/USB_Type_A_Female_Breakout). SparkFun's shop page gives 26.06 x 22.93, which probably includes the socket.
- RUEF250: [Farnell](https://uk.farnell.com/littelfuse/ruef250/pptc-resettable-fuse-rad-rectnglr/dp/2752760) and other distributor listings, not the data sheet.

**Assumed, not confirmed by a source:** board thickness 1.6; height of the micro-USB, USB-A and USB-C sockets; button height; header length below the board; plug body sizes; the USB-A socket's 1.5 A rating; the 1N5819's voltage drop.

#!/usr/bin/env python3
"""Send console commands to the bridge over USB and print what comes back.

  tools/console.py [--boot] [--port P] [--tail S] "command" ["command" ...]
  "~2.5" as a command waits 2.5 s.
Needs pyserial (PlatformIO ships it; run with ~/.platformio/penv/bin/python or any Python that has it).
"""

import argparse
import sys
import time

import serial


def pump(port, seconds, until=None):
    end = time.time() + seconds
    line = b""
    while time.time() < end:
        chunk = port.readline()
        if not chunk:
            continue
        line += chunk
        if not line.endswith(b"\n"):
            continue
        text = line.decode(errors="replace").rstrip()
        line = b""
        print(f"{time.time() - T0:7.2f} {text}", flush=True)
        if until and (text == "OK" or text.startswith("ESP_")):
            return


ap = argparse.ArgumentParser()
ap.add_argument("--port", default="/dev/cu.usbserial-0001")
ap.add_argument("--boot", action="store_true", help="show the boot log")
ap.add_argument("--tail", type=float, default=0.5)
ap.add_argument("commands", nargs="*")
args = ap.parse_args()

T0 = time.time()
p = serial.Serial()
p.port, p.baudrate, p.timeout = args.port, 115200, 0.1
p.dtr = p.rts = False  # opening the port must not reset the board
p.open()
# On this board opening the port resets it anyway, so always start from a clean reset and skip the boot log.
p.rts = True
time.sleep(0.1)
p.rts = False
boot = time.time() + 6
while time.time() < boot:
    raw = p.readline().decode(errors="replace").rstrip()
    if args.boot and raw:
        print(raw)
    if "main: ready" in raw:
        break
T0 = time.time()
for c in args.commands:
    if c.startswith("~"):
        pump(p, float(c[1:]))
        continue
    print(f"{time.time() - T0:7.2f} > {c}", flush=True)
    p.write(c.encode() + b"\n")
    pump(p, 3, until=True)
pump(p, args.tail)
sys.exit(0)

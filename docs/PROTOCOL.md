# Lamp protocol (product 0x27, BLE v5, firmware 14.01)

The protocol was worked out by the [lednetwf_ble](https://github.com/8none1/lednetwf_ble) project; this is the
subset our own lamp uses, plus what we measured on it. Code: `firmware/lib/lednetwf`. For other models see
[LIGHTS.md](LIGHTS.md) and the protocol documents in that project, and for iDeal LED lights the
[description](https://github.com/8none1/idealLED/blob/main/app_protocol.md) in `idealLED`.

## Link

- Service `FFFF`, write `FF01`, notify `FF02`. No pairing. One connection at a time.
- Command frames are 21 bytes, so the MTU must be raised from the default (20 usable bytes) first.
- Frame: `00 <seq> 80 00 00 <len> <len+1> <family>` + command + checksum (sum of the command bytes).
  Family `0A` for queries, `0B` for commands. A repeated `seq` may be dropped by the lamp.
- Advertisement: manufacturer data with company id `5Axx`, holding BLE version, product id and firmware. The
  name comes separately, in the scan response.

## Commands

`F F F` is a 24-bit native fade time in 10 ms units. The last two bytes must be zero, or the command is ignored.

| Command | Bytes |
|---|---|
| Power on / off | `3B 23` / `3B 24`, `00 00 00 00 00 F F F 00 00` |
| Colour | `3B A1 <hue<<7 \| sat, 2 bytes> <bright %> 00 00 F F F 00 00` |
| White | `3B B1 00 00 00 00 <bright %> F F F 00 00` |
| Effect | `38 <effect 37-56> <speed> <bright %>` |
| Query | `81 8A 8B` |

## Report

14 bytes, wrapped by this lamp in JSON (`{"code":0,"payload":"8127…"}`): byte 2 power (`23` on), byte 3 `61` for a
static colour or the effect id, byte 5 effect speed, bytes 6-8 RGB as output (scaled by brightness), byte 9
white level, byte 12 `F0` colour / `0F` white, byte 13 checksum.

## Measured on our lamp, 2026-12-29

- A colour, white or effect command sent while the lamp is off **switches it on**, and a colour fades in from
  black over the given time. The bridge therefore never sends power-on plus colour, which would flash the old colour.
- Effect speed runs from 1 (fastest) to 31 (slowest). The reference driver's `0x38` builder documents the
  opposite for other models. Effect 40, blue ramp: about 90-115 counts/s at speed 1, about 9/s at speed 31.
- Reports sent during a fade carry intermediate values; the lamp also reports by itself when a change completes.
- Brightness is not reported while an effect runs.

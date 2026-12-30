# Supported lights

**Only one model has been tried on real hardware: product `0x27`, Bluetooth version 5.** All others are marked
"Untested model" in the bridge. Their commands follow the [lednetwf_ble](https://github.com/8none1/lednetwf_ble)
integration, and unit tests check that the bridge builds the same packets as that project does, but nobody has seen
them work from this bridge. If you have one, please open an issue and say what works.

For every model: power and brightness, plus what the table lists. Not supported on any model: single LEDs, zones,
microphone and music modes, two-colour effects, and setting the number of LEDs. Only the tested model fades by itself.

The bridge shows the model and product id when you search for lights.

## Names starting with `LEDnetWF` or `IOTWF`

| Product | Model | Besides brightness | Effects | Tested |
|---|---|---|---|---|
| 4 (`0x04`) | Ctrl_RGBW_UFO | colour, white | 20 | no |
| 6 (`0x06`) | Ctrl_Mini_RGBW | colour, white | 20 | no |
| 7 (`0x07`) | Ctrl_Mini_RGBCW | colour, warm to cool white | 20 | no |
| 8 (`0x08`) | Ctrl_Mini_RGB_Mic | colour | 20 | no |
| 9 (`0x09`) | Ctrl_Ceiling_CCT | warm to cool white | none | no |
| 14 (`0x0E`) | FloorLamp_RGBCW | colour, warm to cool white | 20 | no |
| 16 (`0x10`) | ChristmasLight | colour | 20 | no |
| 22 (`0x16`) | Magnetic_CCT | warm to cool white | none | no |
| 23 (`0x17`) | Magnetic_Dim | brightness only | none | no |
| 26 (`0x1A`) | ChristmasLight | colour | 20 | no |
| 27 (`0x1B`) | SprayLight | colour | 20 | no |
| 28 (`0x1C`) | TableLamp_CCT | warm to cool white | none | no |
| 29 (`0x1D`) | FillLight | colour, warm to cool white | named | no |
| 30 (`0x1E`) | CeilingLight_RGBCW | colour, warm to cool white | 20 | no |
| 32 (`0x20`) | Ctrl_Mini_RGBW | colour, white | 20 | no |
| 33 (`0x21`) | Bulb_Dim | brightness only | none | no |
| 37 (`0x25`) | Ctrl_RGBCW_Both | colour, warm to cool white | 20 | no |
| 38 (`0x26`) | Ctrl_Mini_RGBW | colour, white | 20 | no |
| 39 (`0x27`) | Ctrl_Mini_RGBW | colour, white | 20 | **yes**, with Bluetooth version 5 |
| 41 (`0x29`) | MirrorLight | colour, warm to cool white | 20 | no |
| 51 (`0x33`) | Ctrl_Mini_RGB | colour | 20 | no |
| 53 (`0x35`) | Bulb_RGBCW_R120 | colour, warm to cool white | 20 | no |
| 59 (`0x3B`) | Bulb_RGBCW | colour, warm to cool white | 20 | no |
| 60 (`0x3C`) | Ctrl_Mini_RGB_Mic | colour | 20 | no |
| 61 (`0x3D`) | CeilingLamp_Segment | colour, warm to cool white | scenes | no |
| 65 (`0x41`) | Ctrl_Dim | brightness only | none | no |
| 68 (`0x44`) | Bulb_RGBW | colour, white | 20 | no |
| 72 (`0x48`) | Ctrl_Mini_RGBW_Mic | colour, white | 20 | no |
| 82 (`0x52`) | Bulb_CCT | warm to cool white | none | no |
| 83 (`0x53`) | RingLight_0x53 | colour, warm to cool white | named | no |
| 84 (`0x54`) | Downlight_RGBW | colour, white | 20 | no |
| 86 (`0x56`) | RingLight_0x56 | colour | 100 | no |
| 91 (`0x5B`) | Strip_Controller | colour | 20 | no |
| 98 (`0x62`) | Ctrl_CCT | warm to cool white | none | no |
| 128 (`0x80`) | RingLight_0x80 | colour | 100 | no |
| 161 (`0xA1`) | Ctrl_RGB_Symphony | colour | 300 | no |
| 162 (`0xA2`) | Ctrl_RGB_Symphony_new | colour | 100 | no |
| 163 (`0xA3`) | Ctrl_RGB_Symphony_new | colour | 100 | no |
| 164 (`0xA4`) | Ctrl_RGB_Symphony_new | colour | 100 | no |
| 166 (`0xA6`) | Ctrl_RGB_Symphony_new | colour | 100 | no |
| 167 (`0xA7`) | Ctrl_RGB_Symphony_new | colour | 100 | no |
| 169 (`0xA9`) | Ctrl_RGB_Symphony_new | colour | 100 | no |
| 170 (`0xAA`) | Symphony_Line | colour | 100 | no |
| 171 (`0xAB`) | Symphony_Line | colour | 100 | no |
| 172 (`0xAC`) | Symphony_Curtain | colour | 100 | no |
| 173 (`0xAD`) | Symphony_Curtain | colour | 100 | no |
| 209 (`0xD1`) | Digital_Light | colour | 100 | no |
| 225 (`0xE1`) | Ctrl_Ceiling | warm to cool white | none | no |
| 226 (`0xE2`) | Ctrl_Ceiling_Assist | warm to cool white | none | no |

Product 39 with a Bluetooth version below 5 uses other commands, and is untested.

## Names starting with `IOTB`

These have their own product numbers. All are untested.

| Kind | Products | Besides brightness |
|---|---|---|
| String | 87, 88, 100, 132, 134, 195, 197, 203, 224, 231, 232, 245, 252, 253, 257, 514, 519, 527, 528, 541, 552, 553, 554, 557, 576, 577, 579, 580, 586 | colour, named scenes; also white on 88 and 134 |
| Segment | 83, 86, 101, 103, 104, 105, 106, 107, 110, 119, 121, 133, 170, 171, 173, 175, 181, 182, 183, 184, 188, 193, 242, 243, 520, 530, 533, 539, 556, 558, 559, 560, 563, 578, 602, 604, 609 | colour, named scenes; also white on 170 |
| v3 | 62 | colour, 12 effects |
| Dual colour | 73 | named effects only |
| Curtain | any other product | colour, 12 effects (17 on 194) |

Unlisted products that announce themselves as segment lights are treated as such.

## What to expect from an untested light

- The bridge shows what it last sent. It follows changes made elsewhere only where the format of the light's report is
  known; for the rest it reads no more than on or off, or nothing if the light does not answer.
- Something may look wrong: swapped colours, an effect that does not match its name, a brightness that does nothing.

# BLE Dumblight Bridge

Take control of cheap Bluetooth lights. A small ESP32 board near the light puts it on your Wi-Fi, so you are no longer tied
to the phone app it came with.

- **Alexa:** "Alexa, set the sunset to red." An Echo controls the lights directly, with no skill, no hub and no Home Assistant.
- **Home Assistant:** the bridge is discovered by itself, and each light becomes a normal light entity for dashboards and
  automations.
- **Any browser:** the bridge serves its own control page, like [WLED](https://kno.wled.ge) does for LED strips.

Use one or all of them. Everything between the bridge and your lights is local: no account and no cloud service of its own.

It was made for a sunset projector lamp. It also knows more than 100 other products of the same family, and the lights of
the iDeal LED app. Only the sunset lamp has been tested; see [Supported lights](docs/LIGHTS.md).

**The protocols are the work of [lednetwf_ble](https://github.com/8none1/lednetwf_ble) and
[idealLED](https://github.com/8none1/idealLED)** by [@8none1](https://github.com/8none1) and contributors, the original
Home Assistant integrations for these lights. If you already run Home Assistant within Bluetooth range of the light, or with
Bluetooth proxies, use those: they need no bridge and do more. This project is for everyone else, and for lights you want to
keep working without Home Assistant.

```
lamp <--Bluetooth--> ESP32 bridge <--Wi-Fi--> Alexa / Home Assistant / web page
```

<img src="docs/images/lights.png" width="260" alt="The web page of the bridge, controlling a lamp"> <img src="hardware/renders/simple_30pin_closed.png" width="380" alt="Render of the printable case">

- Colour, white, brightness, the light's own effects, and smooth fades (what your model can do)
- Every open page follows changes as they happen
- Set up from a phone: the bridge opens its own setup page
- Updates over Wi-Fi, with a way back if the new version does not start
- [Printable snap-together case](hardware/README.md) (the simple version has been printed once and fits)

## What you need

- **A light** from the [list](docs/LIGHTS.md): the Bluetooth name usually starts with `LEDnetWF`, `IOTWF`, `IOTB`, `ISP-`,
  `IDL-` or `ULK-`. When you search, the bridge marks each one it finds as supported, untested or not supported.
  One bridge is built for up to four lights, but has only been tested with one.
- **A classic ESP32 board** with 4 MB flash, such as a 30-pin or 38-pin DevKit. Not an S2, S3 or C3.
- **A 2.4 GHz Wi-Fi network** that lets devices talk to each other. Guest and "IoT" networks often do not.
- **A computer with [PlatformIO](https://platformio.org/install/cli)** and a USB data cable, to install the firmware once.

## Set up

### 1. Install the firmware

Connect the board over USB, then:

```sh
git clone https://github.com/pvbaudin/ble-dumblight-bridge.git
cd ble-dumblight-bridge/firmware
pio run -e esp32dev -t upload
```

The first build downloads the ESP-IDF tools and takes several minutes. This replaces whatever is on the board.

### 2. Connect it to your Wi-Fi

On your phone, join the Wi-Fi network **BLE-Dumblight-Bridge-XXXXXX**. The setup page opens by itself; if not, go to
`http://192.168.4.1/`. Choose your network and enter its password.

| Choose your network | Enter the password | Done |
|---|---|---|
| <img src="docs/images/setup-1-networks.png" width="240" alt="List of Wi-Fi networks"> | <img src="docs/images/setup-2-password.png" width="240" alt="Password form"> | <img src="docs/images/setup-3-connected.png" width="240" alt="Connected, with the new address of the bridge"> |

Reconnect the phone to your own Wi-Fi and open the address from the last page.

### 3. Add your lamp

A lamp accepts one Bluetooth connection at a time, so first close its phone app or disconnect any other controller.

Under **Add a light**, search. Press **Blink** to see which lamp is which, then **Add**. The lamp is now under **Lights**.

<img src="docs/images/setup-4-find-lamp.png" width="260" alt="Search results, with a lamp blinking">

You can now control it from the page. Next, connect Home Assistant, Alexa or both.

### 4. Add it to Home Assistant

Needs Home Assistant 2026.2 or later.

1. In [HACS](https://hacs.xyz), open **Custom repositories** and add `https://github.com/pvbaudin/ble-dumblight-bridge` with the
   type **Integration**. Download **BLE Dumblight Bridge** and restart Home Assistant. Without HACS, copy
   `custom_components/ble_dumblight_bridge` into your `custom_components` folder and restart.
2. Open **Settings > Devices & services**. BLE Dumblight Bridge is listed under **Discovered**: select **Add**.

<img src="docs/images/home-assistant.png" width="480" alt="A lamp in Home Assistant, with its controls">

Entities, actions and more help: [docs/HOME_ASSISTANT.md](docs/HOME_ASSISTANT.md).

### 5. Use it with Alexa

No skill or Home Assistant needed, only an Echo on the same network. Skip this if Home Assistant already shares these
lights with Alexa, or they appear twice.

1. Give the light a name you can say, on its page under **Lights**.
2. Under **Device**, switch on **Let Alexa control these lights**.
3. Say "Alexa, discover devices" and wait about a minute.

You can then say "Alexa, turn on *name*", "set *name* to 40 percent" or "set *name* to red". The light's effects are not
available by voice. The bridge does this by pretending to be a Philips Hue bridge, which is unofficial: Amazon could break it.

## If something does not work

| Problem | Try |
|---|---|
| The page does not open after Wi-Fi setup | Use the IP address instead of the `.local` name. If that fails too, the network probably isolates its devices: choose another, or allow access to the home network in the router |
| The lamp is not found | Close its phone app, unplug and replug the lamp, move the bridge closer |
| Alexa does not find the light | Check that the Echo is on the same network as the bridge, not a guest network, and discover again |
| Slow reactions | Check the Wi-Fi signal on the bridge's Wi-Fi page and move it closer to the router |
| Wrong network, or a new router | Hold the board's **BOOT** button for 3 seconds and release: the setup network opens for 10 minutes and nothing is lost |
| Start over | Hold **BOOT** for 10 seconds: erases all settings |

The page has no password: anyone on your Wi-Fi can control the lamps and update the bridge.

## In this repository

| Folder | What |
|---|---|
| `firmware/` | ESP-IDF firmware, built with PlatformIO |
| `webui/` | the page the bridge serves, with a mock bridge for development |
| `custom_components/ble_dumblight_bridge/` | Home Assistant integration (at the root because HACS requires it) |
| `hardware/` | [printable case](hardware/README.md) in two versions: simple, and with USB power for the lamp |
| `tools/` | serial console helper, hardware tests, screenshot script |
| `docs/` | [supported lights](docs/LIGHTS.md), [design decisions](docs/DESIGN.md), [HTTP API](docs/API.md), [lamp protocol](docs/PROTOCOL.md), [Home Assistant](docs/HOME_ASSISTANT.md) |

## Tests

```sh
cd firmware && pio test -e native          # protocol, light model, JSON, Hue emulation, network helpers (ASan + UBSan)
cd webui && node --test                    # page logic and browser tests (uses installed Chrome)
python3 -m venv .venv && .venv/bin/pip install -r requirements_test.txt && .venv/bin/python -m pytest
```

Against a real bridge with a connected lamp (`HOST` is its address):

```sh
.venv/bin/python tools/e2e.py HOST                          # API; add --ota FILE to test an update
.venv/bin/python tools/e2e_pairing.py HOST                  # remove, scan, blink, add back
.venv/bin/python tools/e2e_hue.py HOST                      # Hue emulation, acting as an Echo
node tools/e2e_page.mjs http://HOST                         # the page, in Chrome
BRIDGE_HOST=HOST .venv/bin/python -m pytest tests/test_live.py   # inside a Home Assistant core
```

Without a usable network, the `usbtest` build carries the same traffic over the USB cable: flash it with
`pio run -e usbtest -t upload`, run `tools/usb_tunnel.py`, and use `127.0.0.1:8088` as `HOST`. It is for testing only;
flash the normal build afterwards.

`tools/gen_models.py` and `tools/gen_ideal.py` regenerate the model table and the reference packets from checkouts of
`lednetwf_ble` and `idealLED`.
`node tools/screenshots.mjs` regenerates the web page pictures in this file.

## License

[MIT](LICENSE). It contains work from [lednetwf_ble](https://github.com/8none1/lednetwf_ble),
[idealLED](https://github.com/8none1/idealLED) and [cJSON](https://github.com/DaveGamble/cJSON), all also MIT: see [THIRD_PARTY.md](THIRD_PARTY.md).

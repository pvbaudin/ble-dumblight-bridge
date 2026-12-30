# Design decisions

## Why custom firmware rather than an ESPHome Bluetooth proxy

An ESP32 running ESPHome's `bluetooth_proxy` would also solve the range problem, with the existing `lednetwf_ble`
integration unchanged. We build our own because the bridge should be usable without Home Assistant: its own web
page, lamp discovery with a test blink, and Wi-Fi setup from a phone. It also keeps connection handling and
retries next to the lamp instead of across the network. The proxy remains a good fallback.

## Layout

- **One repository.** Firmware, page and integration share one API contract and change together. HACS needs
  `custom_components/` at the root, which does not get in the way of the rest.
- **PlatformIO + ESP-IDF 6.1, C, FreeRTOS.** ESP-IDF is the vendor's framework and requires FreeRTOS: the Wi-Fi and
  Bluetooth stacks run on it, so bare metal is not an option for this job. PlatformIO pins the toolchain and runs host tests.
- **NimBLE, not Bluedroid.** We only need a BLE central; NimBLE uses much less flash and RAM.
- **Logic in plain C libraries** (`firmware/lib`): protocol, light model, JSON codec, Hue emulation, DNS and header checks have no
  ESP dependencies and are tested on the host with sanitizers. `firmware/src` holds only what needs hardware.

## Models

- **Everything about a model is data or a pure function.** `lw_dev_t` holds what the advertisement says (product, versions,
  name family); `lw_models.c` turns it plus a command into bytes. The rest of the firmware asks `lw_caps()` what a light
  can do, and never looks at product ids.
- **Untested models are checked against the original project, not against our reading of it.** `tools/gen_models.py` runs
  the device class of `lednetwf_ble` for each model and records about 7,800 packets (`gen_ideal.py` does it for `idealLED`); the C code must build the same bytes.
  That catches porting mistakes, but not mistakes in the original.
- **Reports are only believed where their format is known** from captures; otherwise only on/off is read. A wrong guess
  would make the page and Home Assistant jump to wrong colours.
- An untested light that never answers a query is still controlled, with the state we sent. For the tested one silence
  means a broken link.
- **iDeal LED lights are a second protocol behind the same functions.** One command there is several encrypted writes with
  answers in between, so a packet can hold a list of writes, and the Bluetooth manager only has to know "write this, then
  wait for that". Everything above it is unchanged.
- Only our own lamp is known to switch on with a colour command. Others get a power command first.
- Brightness is perceived brightness: the lamp gets its square. One curve for all models.

## BLE manager

- One task owns all link state. NimBLE callbacks only post events to its queue, so there is no locking inside the
  state machines. Public functions take a mutex, change state and wake the task.
- **Links are held open.** Connecting takes 1-3 s, which would be felt on every command.
- **Latest wins.** Requests that arrive while a write is in flight are merged into one, so dragging a slider cannot
  build a backlog. Writes are acknowledged, which gives ordering and failure detection.
- **The requested state is shown, not the raw report.** The lamp rounds values and reports intermediate ones during
  a fade. Reports are ignored until the fade is over; then the lamp is queried, and its answer is adopted if it really
  differs (for example, someone used the vendor app).
- Commands to a disconnected lamp fail with `503` instead of being queued: a light that changes minutes later is
  worse than an error.
- Four lamps plus one spare slot for blinking a lamp that has not been added yet.

## Network

- REST for commands, WebSocket for state. HTTP is easy to inspect and needs no broker. MQTT was the alternative; it
  would add a dependency and still leave the web page needing its own API.
- All socket writes to WebSocket clients happen on the server task; other tasks only set "dirty" bits.
- Wi-Fi modem sleep stays on because sharing the radio with Bluetooth requires it.

## Alexa

- **Hue emulation, not a skill.** A skill runs in the cloud and would need a server, accounts and a login. An Echo controls
  a Hue bridge directly over the local network, so the bridge pretends to be one.
- **Not Matter, on this board.** Matter would be the official way, but has to share about 80 KB of free memory with
  Bluetooth, which cannot be switched off after pairing as Matter devices normally do. An ESP32-S3 with PSRAM could do it.
- It is unofficial and Amazon can break it, so it is an extra: nothing else depends on it.
- **Off by default**, because Home Assistant may already share the same lights with Alexa.
- Alexa compares what it set with what it reads back. Colours are stored as 8-bit RGB, so the requested hue and saturation
  are remembered and returned unrounded.

## Security

- **No login: everyone on the LAN can control the lamps, change settings and upload firmware.** That matches comparable
  devices (WLED, default ESPHome), but put the bridge on a trusted network. Adding a password is possible later.
- Web pages elsewhere cannot drive the bridge through a visitor's browser: mutations need a content type that forces a
  CORS preflight, foreign `Origin`s are refused on the WebSocket, and unknown `Host` headers are refused.
- The setup access point is open, so the Wi-Fi password crosses the air unencrypted during setup, for the few minutes
  the portal is up. A fixed password printed in this repository would not improve that.
- Wi-Fi credentials are stored unencrypted in flash; someone holding the board can read them.

## Updates

Two equal app slots. Uploaded images are checked for the project name and checksum. A new image must run for 30 s with
the web server up, and with Wi-Fi connected if configured, before it is kept; a reset before that boots the old one.

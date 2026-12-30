# Bridge HTTP / WebSocket API (v1)

This is the contract between the firmware, the on-device web UI and the Home
Assistant integration. Change it here first, then in all three.

- Base URL `http://<host>/api`. Bodies and responses are JSON (UTF-8).
- Default hostname `ble-dumblight-bridge-<id>.local`, where `<id>` is the last 3 bytes of the Wi-Fi MAC in lower-case hex.
- mDNS service: `_dumblight._tcp`, port 80, TXT `id=<full mac, 12 hex>`, `name=<name>`, `version=<fw>`, `api=1`.
- **Every mutating request (POST/PATCH/DELETE) must carry `Content-Type: application/json`**, even with no
  body (`/api/ota` uses `application/octet-stream`). Otherwise: `415`. This stops a web page elsewhere from
  driving the bridge with a "simple" cross-site request. No CORS headers are ever sent.
- WebSocket upgrades with an `Origin` header whose host differs from `Host` are refused (`403`).
- The `Host` header must be an IP address or start with the bridge's hostname, else `403`. This defeats DNS rebinding.
- There is no login. The trust model is "whoever is on the LAN" (see DESIGN.md).

## Errors

Non-2xx responses have `{"error": "<code>", "message": "<human readable>"}`.

| HTTP | code | when |
|---|---|---|
| 400 | `bad_request` | malformed JSON, wrong type, out of range |
| 404 | `not_found` | unknown light / route |
| 409 | `exists`, `full`, `busy` | already added; no free slot; another operation is in progress |
| 403 | `forbidden` | foreign `Host` or `Origin` |
| 415 | `content_type` | see above |
| 422 | `unsupported` | the device is not of a supported type |
| 503 | `offline` | the light is not currently connected |

## Objects

### Info

```json
{
  "id": "a0a3b3a1b2c3", "name": "BLE Dumblight Bridge", "version": "0.2.0", "api": 1,
  "hostname": "ble-dumblight-bridge-a1b2c3", "max_lights": 4, "hue_emulation": false,
  "uptime": 1234, "free_heap": 120000, "min_free_heap": 90000, "reset_reason": "poweron",
  "wifi": {"mode": "sta", "connected": true, "ssid": "Home", "ip": "192.168.1.50", "rssi": -52}
}
```

`hue_emulation` is missing before firmware 0.2. `wifi.mode` is `ap` (setup portal only), `apsta` (portal up while also trying/holding a network) or `sta`.
`ssid` is `""`, `ip` is `""` and `rssi` is `0` when not connected to a network.

### Light

```json
{
  "id": "08b61f0a1b2c", "address": "08:B6:1F:0A:1B:2C", "name": "Desk sunset",
  "model": "Ctrl_Mini_RGBW", "product_id": 39, "firmware": "14.01", "ble_version": 5,
  "tested": true, "modes": ["rgb", "white", "effect"], "fades": true,
  "connected": true, "rssi": -48,
  "state": {
    "on": true, "mode": "rgb", "brightness": 255, "rgb": [255, 80, 0],
    "effect": null, "effect_speed": 50
  }
}
```

- `id` is the BLE address, lower case, no separators. It is the stable identity.
- `tested` is false for models that nobody has tried with this firmware.
- `modes`: what the light can do besides power and brightness, any of `rgb`, `white` (one kind), `color_temp` (warm to cool
  white) and `effect`. Empty for a plain dimmer. `fades`: whether it honours `transition`.
- `state.mode`: one of these, or `brightness` for a light without any colour or white. `rgb` is always the full-brightness colour (max channel = 255);
  it keeps the last colour in other modes.
- `state.color_temp`, in kelvin, is present only for lights with that mode, and keeps its last value in other modes.
- `brightness` 1-255. It keeps its last value while the light is off. It is perceived brightness: the bridge sends the
  lamp its square, so 128 looks about half as bright as 255.
- `effect` is an effect id, from the light's own list, in `effect` mode, else `null`. `effect_speed` 0-100 (100 = fastest).
- `rssi` is the last measured value; `0` when there is none.
- `state` is `null` until the first report has been received from the light. `firmware` and `model` may be `""`.

### Discovered device

```json
{
  "address": "08:B6:1F:0A:1B:2C", "id": "08b61f0a1b2c", "name": "LEDnetWF02002728ABCD",
  "rssi": -48, "product_id": 39, "model": "Ctrl_Mini_RGBW", "ble_version": 5,
  "supported": true, "tested": true, "added": false
}
```

`product_id` and `ble_version` are `null` when unknown. The list is sorted by RSSI, strongest first.

## Endpoints

| Method and path | Body | Returns |
|---|---|---|
| `GET /info` | | Info |
| `PATCH /info` | `{"name": "...", "hue_emulation": true}`, at least one (`name`: 1-32 bytes UTF-8) | Info |
| `GET /effects` | | the effects of product 39; kept for clients made for firmware 0.1 |
| `GET /lights` | | `{"lights": [Light, ...]}` |
| `POST /lights` | `{"address": "...", "name": "..."}` (`name` optional) | `201` Light |
| `GET /lights/{id}` | | Light |
| `GET /lights/{id}/effects` | | `{"effects": [{"id": 37, "name": "Seven color cross fade"}, ...]}`, up to 300 |
| `PATCH /lights/{id}` | `{"name": "..."}` | Light |
| `DELETE /lights/{id}` | | `204` |
| `POST /lights/{id}/state` | StateRequest | `202` Light (optimistic state) |
| `POST /scan` | `{"duration": 10}` optional, 3-30 s | `202 {"scanning": true}` |
| `GET /scan` | | `{"scanning": false, "devices": [Discovered, ...]}` |
| `POST /identify` | `{"address": "..."}` | `202 {"status": "started"}` |
| `GET /wifi` | | same object as `Info.wifi` plus `"last_error": ""` |
| `GET /wifi/scan` | | `{"networks": [{"ssid": "Home", "rssi": -52, "secure": true}]}` (blocks 2-4 s; duplicates merged) |
| `POST /wifi` | `{"ssid": "...", "password": "..."}` | `202 {"status": "connecting"}` |
| `DELETE /wifi` | | `202`, forgets the network and restarts the setup portal |
| `POST /ota` | raw firmware image, `Content-Type: application/octet-stream` | `200 {"status": "rebooting"}` |
| `POST /reboot` | | `202 {"status": "rebooting"}` |
| `POST /factory_reset` | `{"confirm": true}` | `202 {"status": "rebooting"}` |

### StateRequest

All fields optional; at least one is required. Unknown fields are ignored.

| Field | Type | Meaning |
|---|---|---|
| `on` | bool | power. Any other field implies `on: true` unless `on` is `false` |
| `brightness` | 1-255 | |
| `rgb` | `[r, g, b]` 0-255 | switches to `rgb` mode. Only hue and saturation count: it is scaled to full brightness, and `[0,0,0]` keeps the last colour |
| `white` | `true` | switches to white, at the last colour temperature if the light has one |
| `color_temp` | kelvin | switches to white of this temperature; limited to 2700-6500 |
| `effect` | id from the light's list | switches to `effect` mode |
| `effect_speed` | 0-100 | applies to the running or requested effect; otherwise remembered for the next one, also together with `on: false` |
| `transition` | number, seconds, 0-600 | native fade, ignored by lights without `fades`; when absent the bridge uses 0.5 s for power and 1 s for brightness, colour and white; `0` changes at once |

`rgb`, `white`, `color_temp` and `effect` are mutually exclusive (`400` when combined), and one that the light does not
have is refused with `400`. `transition` is ignored for effects.

### Identify (test signal)

Works on any supported discovered address, added or not. The bridge connects if needed, blinks the light
visibly for about 4 s, restores its previous state, and drops the link again when the light is not an added one.
Progress is reported by WebSocket `identify` events. One at a time (`409 busy`).

### Wi-Fi provisioning

With no stored network the bridge runs an open access point `BLE-Dumblight-Bridge-XXXXXX` with a captive portal at
`http://192.168.4.1/`. On `POST /wifi` it tries the network with the portal still up (`apsta`); clients poll
`GET /wifi` until `connected` is true or `last_error` is set (`auth`, `not_found`, `timeout`). Credentials are saved
only after a successful connection. The portal closes 60 s after success. If a stored network stays
unreachable for 3 minutes the portal comes back while retries continue. Holding the BOOT button for 3-9 seconds
opens the portal for 10 minutes next to the current connection, so the bridge can be moved to another network.

## Hue emulation

For Alexa. Off by default; `PATCH /info` switches it, and the choice is kept. While it is on, the bridge also answers
like a Philips Hue bridge (API version 1), modelled on Home Assistant's `emulated_hue`. While it is off, all of this is `404`.

- **Discovery:** SSDP on UDP 1900 (`M-SEARCH` for `ssdp:all`, `upnp:rootdevice` or `...:device:basic:1`), which points to
  `GET /description.xml`.
- **Routes**, next to the ones above: `POST /api` (always hands out the user `dumblight`), `GET /api/{user}/lights`,
  `GET /api/{user}/lights/{n}`, `PUT /api/{user}/lights/{n}/state`, `GET /api/{user}/config`, `GET /api/{user}/groups`
  (empty), `GET /api/dumblight`. Any `{user}` is accepted: there is no login here either.
- `{n}` comes from the light's address, so it does not change when other lights are added or removed.
- **State:** `on`, `bri`, `hue`, `sat`, `ct`, `transitiontime`. What the light cannot do is ignored; if nothing is left the
  answer is error 6. `sat: 0` uses the light's own white. `xy`, effects, groups and scenes are not supported.
- Errors come the Hue way: HTTP 200 with `[{"error": {...}}]`; 201 means the light is not reachable.
- `PUT` needs no `Content-Type`, because an Echo does not send a JSON one. A web page elsewhere still cannot use it: a
  cross-site `PUT` always needs a CORS preflight, which is never granted. The `Host` check applies as usual.

## WebSocket `/api/ws`

Server to client only (client messages are ignored). Text frames, each `{"type": ..., ...}`:

| type | payload | when |
|---|---|---|
| `lights` | `"lights": [Light, ...]` full list | on connect, and on any change (coalesced, at most ~10/s) |
| `info` | `"info": Info` | on connect, on name / network change, and every 30 s (doubles as a heartbeat) |
| `scan` | `"scanning": bool, "devices": [...]` | during a scan about every second, and at its end |
| `identify` | `"address": "...", "status": "connecting" / "blinking" / "done" / "failed"` | identify progress |

Clients should reconnect when nothing arrives for 75 s.

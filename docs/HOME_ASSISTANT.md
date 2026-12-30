# Home Assistant integration

The `ble_dumblight_bridge` integration adds the lamps of a BLE Dumblight Bridge to Home Assistant. It talks to the bridge
directly over your local network. The bridge pushes every change, so nothing is polled and no cloud service is used.

It needs Home Assistant 2026.2 or later. Set up the bridge first: it must be on your Wi-Fi network. You add and
delete lamps in the web page of the bridge, not in Home Assistant.

## Install

With HACS:

1. In HACS, open the menu at the top right and choose **Custom repositories**.
2. Add `https://github.com/pvbaudin/ble-dumblight-bridge` with the type **Integration**.
3. Find **BLE Dumblight Bridge** in HACS and download it.
4. Restart Home Assistant.

By hand:

1. Copy the folder `custom_components/ble_dumblight_bridge` into the `custom_components` folder of your Home Assistant
   configuration directory (the one with `configuration.yaml`). Create `custom_components` if it does not exist.
2. Restart Home Assistant.

## Set up

Home Assistant normally finds the bridge by itself. Open **Settings > Devices & services**, look for
**BLE Dumblight Bridge** under **Discovered**, and select **Add**.

If it is not there, select **Add integration**, search for **BLE Dumblight Bridge**, and enter the IP address or hostname
of the bridge, for example `192.168.1.50` or `ble-dumblight-bridge-a1b2c3.local`.

When the IP address of the bridge changes, discovery updates it. Without discovery, open the menu of the
integration entry and choose **Reconfigure**, or give the bridge a fixed address in your router.

## Devices and entities

The bridge is one device, with a link to its web page. Each lamp is a device of its own. Lamps that you add to or
delete from the bridge appear and disappear in Home Assistant without a restart. Deleting a lamp from the bridge also
removes its device and entities from Home Assistant.

Each lamp has:

| Entity | What it does |
|---|---|
| Light | Power and brightness, and what the model has of color, white, color temperature, effects and transitions |
| Effect speed (number) | 0 to 100 %, where 100 is the fastest. Only for lights with effects |
| Identify (button) | Blinks the lamp for about 4 seconds |
| Bluetooth signal (sensor) | Signal strength between the bridge and the lamp. Disabled by default |

The bridge has:

| Entity | What it does |
|---|---|
| Restart (button) | Restarts the bridge. The lamps are unavailable for a short time |
| Last restart (sensor) | When the bridge last started |
| Wi-Fi signal (sensor) | Signal strength of the Wi-Fi connection. Disabled by default |

To use a disabled sensor, open it from the device page and enable it in its settings.

### Notes on the light

- [Most models are untested](LIGHTS.md).
- Color and white are separate modes. To select the white channel in an action, use `white` with a brightness from
  1 to 255:

  ```yaml
  action: light.turn_on
  target:
    entity_id: light.desk_sunset
  data:
    white: 180
    transition: 5
  ```

- The effect `off` stops the running effect and returns to the last color.
- Turning a lamp on without a brightness uses the last one.
- The lamp does the fade itself. The longest transition is 600 seconds; longer values are shortened to that.
  Transitions have no influence on effects.

## Troubleshooting

**The bridge is not discovered.** Discovery uses mDNS, which does not cross from one VLAN or subnet to another. If
the bridge is on a separate network (often the case for IoT devices), either turn on an mDNS repeater or reflector in
your router, or add the bridge by IP address. Home Assistant must be able to open TCP port 80 on the bridge. A
`.local` name also depends on mDNS, so use the IP address in that case. If Home Assistant runs in Docker, discovery
needs host networking.

**All entities are unavailable.** Home Assistant cannot reach the bridge. Check that it has power, and open its web
page from a computer on the same network. If the page works, check that its address is still the one in the
integration entry, and use **Reconfigure** if not. If the page does not work and a Wi-Fi network named
`BLE-Dumblight-Bridge-XXXXXX` is visible, the bridge lost its Wi-Fi network: join that network and set up Wi-Fi again. Home
Assistant keeps trying, at most one minute apart, and recovers by itself. If the bridge loses power, it can take about
a minute and a half before the entities become unavailable.

**One lamp is unavailable.** The bridge is reachable but has no Bluetooth connection to the lamp. Check that the lamp
has power and is in range. The Bluetooth signal sensor helps to find a better place for the bridge. Many lamps accept
only one connection, so also close the phone app of the lamp.

**Reporting a problem.** Open the integration entry and choose **Download diagnostics**. The file leaves out the
network name, IP address, hostname and hardware addresses. The names you gave to the bridge and the lamps are in it.

"""Tests for the entities and the requests they send."""

from __future__ import annotations

from typing import Any

import pytest
from pytest_homeassistant_custom_component.common import MockConfigEntry

from custom_components.ble_dumblight_bridge.const import DOMAIN
from homeassistant.components.light import LightEntityFeature
from homeassistant.const import EntityCategory
from homeassistant.core import HomeAssistant, State
from homeassistant.exceptions import HomeAssistantError, ServiceValidationError
from homeassistant.helpers import entity_registry as er
from homeassistant.helpers.state import async_reproduce_state

from .fake_bridge import BRIDGE_ID, LIGHT_1, LIGHT_2, FakeBridge, make_light
from .helpers import LIGHT, wait_for, wait_for_state

STATE_PATH = f"/api/lights/{LIGHT_1}/state"
SPEED = "number.desk_sunset_effect_speed"


async def call_light(hass: HomeAssistant, service: str, **data: Any) -> None:
    await hass.services.async_call(
        "light", service, {"entity_id": LIGHT} | data, blocking=True
    )


async def set_state(hass: HomeAssistant, bridge: FakeBridge, **state: Any) -> None:
    """Change the lamp from outside, and wait until Home Assistant knows."""
    bridge.lights[0]["state"] |= state
    before = hass.states.get(LIGHT)
    await bridge.push_lights()
    await wait_for(hass, lambda: hass.states.get(LIGHT) is not before)


async def test_light_attributes(
    hass: HomeAssistant, bridge: FakeBridge, loaded: MockConfigEntry
) -> None:
    attributes = hass.states.get(LIGHT).attributes
    assert set(attributes["supported_color_modes"]) == {"rgb", "white"}
    assert attributes["color_mode"] == "rgb"
    assert attributes["rgb_color"] == (255, 80, 0)
    assert attributes["brightness"] == 200
    assert attributes["effect"] == "off"
    assert attributes["effect_list"] == [
        "off",
        "Seven color cross fade",
        "Red gradual change",
    ]

    await set_state(hass, bridge, mode="white")
    attributes = hass.states.get(LIGHT).attributes
    assert attributes["color_mode"] == "white"
    assert attributes["brightness"] == 200

    await set_state(hass, bridge, mode="effect", effect=38)
    attributes = hass.states.get(LIGHT).attributes
    assert attributes["color_mode"] == "brightness"
    assert attributes["effect"] == "Red gradual change"

    await set_state(hass, bridge, effect=56)
    assert hass.states.get(LIGHT).attributes["effect"] == "56"


async def test_light_before_first_report(
    hass: HomeAssistant,
    bridge: FakeBridge,
    entry: MockConfigEntry,
    caplog: pytest.LogCaptureFixture,
) -> None:
    bridge.lights[0]["state"] = None
    assert await hass.config_entries.async_setup(entry.entry_id)
    await hass.async_block_till_done()
    assert hass.states.get(LIGHT).state == "unknown"
    assert hass.states.get(SPEED).state == "unknown"
    assert "ERROR" not in caplog.text
    light = hass.data["light"].get_entity(LIGHT)
    assert (light.brightness, light.color_mode, light.rgb_color, light.effect) == (
        None,
        None,
        None,
        None,
    )


@pytest.mark.parametrize(
    ("data", "body"),
    [
        ({}, {"on": True}),
        ({"brightness": 128}, {"on": True, "brightness": 128}),
        ({"brightness_pct": 100}, {"on": True, "brightness": 255}),
        ({"rgb_color": [0, 0, 255]}, {"on": True, "rgb": [0, 0, 255]}),
        ({"hs_color": [0, 100]}, {"on": True, "rgb": [255, 0, 0]}),
        (
            {"rgb_color": [0, 0, 255], "brightness": 10, "transition": 2.5},
            {"on": True, "rgb": [0, 0, 255], "brightness": 10, "transition": 2.5},
        ),
        ({"white": 90}, {"on": True, "white": True, "brightness": 90}),
        # Home Assistant fills in the last known brightness.
        ({"white": True}, {"on": True, "white": True, "brightness": 200}),
        (
            {"white": 90, "transition": 3},
            {"on": True, "white": True, "brightness": 90, "transition": 3},
        ),
        ({"effect": "Red gradual change"}, {"on": True, "effect": 38}),
        (
            {"effect": "Red gradual change", "brightness": 50},
            {"on": True, "effect": 38, "brightness": 50},
        ),
        ({"transition": 3000}, {"on": True, "transition": 600}),
        # No effect is running, so there is nothing to stop.
        ({"effect": "off"}, {"on": True}),
        ({"brightness": 0}, {"on": False}),
    ],
)
async def test_turn_on(
    hass: HomeAssistant,
    bridge: FakeBridge,
    loaded: MockConfigEntry,
    data: dict[str, Any],
    body: dict[str, Any],
) -> None:
    await call_light(hass, "turn_on", **data)
    assert bridge.requests == [("POST", STATE_PATH, body)]


async def test_effect_off_returns_to_last_color(
    hass: HomeAssistant, bridge: FakeBridge, loaded: MockConfigEntry
) -> None:
    await call_light(hass, "turn_on", effect="Seven color cross fade")
    assert hass.states.get(LIGHT).attributes["effect"] == "Seven color cross fade"
    bridge.requests.clear()

    await call_light(hass, "turn_on", effect="off")
    assert bridge.requests == [("POST", STATE_PATH, {"on": True, "rgb": [255, 80, 0]})]
    assert hass.states.get(LIGHT).attributes["effect"] == "off"
    assert hass.states.get(LIGHT).attributes["color_mode"] == "rgb"


async def test_turn_off_and_last_brightness(
    hass: HomeAssistant, bridge: FakeBridge, loaded: MockConfigEntry
) -> None:
    await call_light(hass, "turn_off")
    assert bridge.requests == [("POST", STATE_PATH, {"on": False})]
    # From the response, without waiting for a push.
    assert hass.states.get(LIGHT).state == "off"
    bridge.requests.clear()

    await call_light(hass, "turn_off", transition=4)
    await call_light(hass, "turn_on")
    assert bridge.requests == [
        ("POST", STATE_PATH, {"on": False, "transition": 4}),
        ("POST", STATE_PATH, {"on": True}),
    ]
    assert hass.states.get(LIGHT).attributes["brightness"] == 200


@pytest.mark.parametrize(
    ("state", "body"),
    [
        ({}, {"on": True, "rgb": [255, 80, 0], "brightness": 200}),
        ({"mode": "white"}, {"on": True, "white": True, "brightness": 200}),
        (
            {"mode": "effect", "effect": 38},
            {"on": True, "effect": 38, "brightness": 200},
        ),
    ],
)
async def test_scene(
    hass: HomeAssistant,
    bridge: FakeBridge,
    loaded: MockConfigEntry,
    state: dict[str, Any],
    body: dict[str, Any],
) -> None:
    """A state captured by a scene is restored with a single request."""
    if state:
        await set_state(hass, bridge, **state)
    captured = hass.states.get(LIGHT)
    await call_light(hass, "turn_off")
    bridge.requests.clear()
    await async_reproduce_state(hass, State(LIGHT, "on", captured.attributes))
    assert bridge.requests == [("POST", STATE_PATH, body)]


async def test_unknown_effect(
    hass: HomeAssistant, bridge: FakeBridge, loaded: MockConfigEntry
) -> None:
    with pytest.raises(ServiceValidationError) as caught:
        await call_light(hass, "turn_on", effect="Disco")
    assert caught.value.translation_key == "unknown_effect"
    assert bridge.requests == []


@pytest.mark.parametrize(
    ("status", "code", "key"),
    [
        (503, "offline", "light_offline"),
        (404, "not_found", "light_not_found"),
        (409, "busy", "busy"),
        (400, "bad_request", "request_failed"),
    ],
)
async def test_errors(
    hass: HomeAssistant,
    bridge: FakeBridge,
    loaded: MockConfigEntry,
    status: int,
    code: str,
    key: str,
) -> None:
    bridge.overrides[STATE_PATH] = (status, {"error": code, "message": "Nope"})
    with pytest.raises(HomeAssistantError) as caught:
        await call_light(hass, "turn_on")
    assert caught.value.translation_domain == DOMAIN
    assert caught.value.translation_key == key
    assert str(caught.value) != key  # the translation exists


async def test_connection_error(
    hass: HomeAssistant, bridge: FakeBridge, loaded: MockConfigEntry
) -> None:
    loaded.runtime_data.client._timeout = type(loaded.runtime_data.client._timeout)(
        total=0.05
    )
    bridge.delay = 0.3
    with pytest.raises(HomeAssistantError) as caught:
        await call_light(hass, "turn_on")
    assert caught.value.translation_key == "cannot_connect"


async def test_response_for_deleted_lamp_is_ignored(
    hass: HomeAssistant, bridge: FakeBridge, loaded: MockConfigEntry
) -> None:
    coordinator = loaded.runtime_data
    light = coordinator.data.lights[LIGHT_1]
    bridge.lights = []
    await bridge.push_lights()
    await wait_for(hass, lambda: not coordinator.data.lights)
    coordinator.async_set_light(light)
    assert not coordinator.data.lights


async def test_effect_speed(
    hass: HomeAssistant,
    bridge: FakeBridge,
    loaded: MockConfigEntry,
    entity_registry: er.EntityRegistry,
) -> None:
    assert entity_registry.async_get(SPEED).entity_category is EntityCategory.CONFIG
    await hass.services.async_call(
        "number", "set_value", {"entity_id": SPEED, "value": 80}, blocking=True
    )
    assert hass.states.get(SPEED).state == "80"

    # Must not turn on a lamp that is off.
    await set_state(hass, bridge, on=False)
    await hass.services.async_call(
        "number", "set_value", {"entity_id": SPEED, "value": 20}, blocking=True
    )
    assert bridge.requests == [
        ("POST", STATE_PATH, {"effect_speed": 80}),
        ("POST", STATE_PATH, {"effect_speed": 20, "on": False}),
    ]
    assert hass.states.get(LIGHT).state == "off"


async def test_buttons(
    hass: HomeAssistant, bridge: FakeBridge, loaded: MockConfigEntry
) -> None:
    for entity_id in (
        "button.desk_sunset_identify",
        "button.ble_dumblight_bridge_restart",
    ):
        await hass.services.async_call(
            "button", "press", {"entity_id": entity_id}, blocking=True
        )
    assert bridge.requests == [
        ("POST", "/api/identify", {"address": "08:B6:1F:0A:1B:2C"}),
        ("POST", "/api/reboot", None),
    ]


async def test_signal_sensors(
    hass: HomeAssistant,
    bridge: FakeBridge,
    entry: MockConfigEntry,
    entity_registry: er.EntityRegistry,
) -> None:
    unique_ids = (f"{LIGHT_1}_ble_signal", f"{BRIDGE_ID}_wifi_signal")
    assert await hass.config_entries.async_setup(entry.entry_id)
    ble, wifi = (
        entity_registry.async_get_entity_id("sensor", DOMAIN, unique_id)
        for unique_id in unique_ids
    )
    assert (ble, wifi) == (
        "sensor.desk_sunset_bluetooth_signal",
        "sensor.ble_dumblight_bridge_wi_fi_signal",
    )
    for entity_id in (ble, wifi):
        disabled_by = entity_registry.async_get(entity_id).disabled_by
        assert disabled_by is er.RegistryEntryDisabler.INTEGRATION
        entity_registry.async_update_entity(entity_id, disabled_by=None)

    await hass.config_entries.async_reload(entry.entry_id)
    await bridge.wait_connected()
    assert hass.states.get(ble).state == "-48"
    assert hass.states.get(wifi).state == "-52"

    bridge.info["wifi"]["rssi"] = 0
    await bridge.push_info()
    await wait_for_state(hass, wifi, "unknown")


async def _load_model(
    hass: HomeAssistant,
    bridge: FakeBridge,
    entry: MockConfigEntry,
    modes: list[str],
    **state: Any,
) -> dict[str, Any]:
    bridge.lights[0] |= {"modes": modes, "fades": False, "tested": False}
    bridge.lights[0]["state"] |= state
    assert await hass.config_entries.async_setup(entry.entry_id)
    await hass.async_block_till_done()
    await bridge.wait_connected()
    return dict(hass.states.get(LIGHT).attributes)


async def test_model_with_color_temperature(
    hass: HomeAssistant, bridge: FakeBridge, entry: MockConfigEntry
) -> None:
    attributes = await _load_model(
        hass, bridge, entry, ["rgb", "color_temp", "effect"], color_temp=3000
    )
    assert set(attributes["supported_color_modes"]) == {"rgb", "color_temp"}
    assert attributes["supported_features"] == LightEntityFeature.EFFECT
    assert attributes["min_color_temp_kelvin"] == 2700
    assert attributes["max_color_temp_kelvin"] == 6500

    await call_light(hass, "turn_on", color_temp_kelvin=4000, brightness=90)
    assert bridge.requests[-1][2] == {"on": True, "color_temp": 4000, "brightness": 90}
    attributes = hass.states.get(LIGHT).attributes
    assert attributes["color_mode"] == "color_temp"
    assert attributes["color_temp_kelvin"] == 4000


async def test_model_with_only_brightness(
    hass: HomeAssistant, bridge: FakeBridge, entry: MockConfigEntry
) -> None:
    attributes = await _load_model(hass, bridge, entry, [], mode="brightness")
    assert attributes["supported_color_modes"] == ["brightness"]
    assert attributes["color_mode"] == "brightness"
    assert attributes["supported_features"] == 0
    assert "effect_list" not in attributes
    assert hass.states.get(SPEED) is None

    # Lights without fades of their own do not get a transition.
    await call_light(hass, "turn_on", brightness=90)
    await call_light(hass, "turn_off", transition=3)
    assert [body for _, _, body in bridge.requests] == [
        {"on": True, "brightness": 90},
        {"on": False},
    ]


async def test_model_with_only_white(
    hass: HomeAssistant, bridge: FakeBridge, entry: MockConfigEntry
) -> None:
    attributes = await _load_model(
        hass, bridge, entry, ["white", "effect"], mode="white"
    )
    assert attributes["supported_color_modes"] == ["brightness"]
    assert attributes["color_mode"] == "brightness"
    await set_state(hass, bridge, mode="effect", effect=38)
    await call_light(hass, "turn_on", effect="off")
    assert bridge.requests[-1][2] == {"on": True, "white": True}


async def test_model_with_only_effects(
    hass: HomeAssistant, bridge: FakeBridge, entry: MockConfigEntry
) -> None:
    attributes = await _load_model(hass, bridge, entry, ["effect"], mode="brightness")
    assert attributes["effect_list"] == ["Seven color cross fade", "Red gradual change"]
    await call_light(hass, "turn_on", effect="Red gradual change")
    assert bridge.requests[-1][2] == {"on": True, "effect": 38}
    assert hass.states.get(LIGHT).attributes["effect"] == "Red gradual change"


async def test_lamps_have_their_own_effects(
    hass: HomeAssistant, bridge: FakeBridge, loaded: MockConfigEntry
) -> None:
    """A lamp added later gets the list of its model."""
    bridge.overrides[f"/api/lights/{LIGHT_2}/effects"] = (
        200,
        {"effects": [{"id": 1, "name": "Meteor"}]},
    )
    bridge.lights.append(make_light(LIGHT_2, "Strip"))
    await bridge.push_lights()
    await wait_for_state(hass, "light.strip", "on")
    assert hass.states.get("light.strip").attributes["effect_list"] == ["off", "Meteor"]
    assert "Meteor" not in hass.states.get(LIGHT).attributes["effect_list"]

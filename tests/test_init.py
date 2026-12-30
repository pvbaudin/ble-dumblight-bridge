"""Tests for setup, push updates, reconnection and unload."""

from __future__ import annotations

import asyncio
from datetime import datetime
import json
from pathlib import Path
from unittest.mock import patch

import pytest
from pytest_homeassistant_custom_component.common import MockConfigEntry

from custom_components.ble_dumblight_bridge.const import DOMAIN
from homeassistant.config_entries import ConfigEntryState
from homeassistant.const import STATE_UNAVAILABLE
from homeassistant.core import Event, HomeAssistant, callback
from homeassistant.helpers import device_registry as dr, entity_registry as er

from .fake_bridge import BRIDGE_ID, LIGHT_1, LIGHT_2, FakeBridge, make_light
from .helpers import LIGHT, wait_for, wait_for_state

COMPONENT = Path(__file__).parent.parent / "custom_components" / DOMAIN


def record_states(hass: HomeAssistant, entity_id: str) -> list[str | None]:
    states: list[str | None] = []

    @callback
    def record(event: Event) -> None:
        if event.data["entity_id"] == entity_id:
            new = event.data["new_state"]
            states.append(new.state if new else None)

    hass.bus.async_listen("state_changed", record)
    return states


def websocket_tasks() -> list[asyncio.Task]:
    return [t for t in asyncio.all_tasks() if "WebSocket" in t.get_name()]


def test_translations_match_strings() -> None:
    strings = json.loads((COMPONENT / "strings.json").read_text(encoding="utf-8"))
    english = json.loads(
        (COMPONENT / "translations" / "en.json").read_text(encoding="utf-8")
    )
    assert strings == english


async def test_setup_and_unload(
    hass: HomeAssistant, bridge: FakeBridge, loaded: MockConfigEntry
) -> None:
    assert loaded.state is ConfigEntryState.LOADED
    assert hass.states.get(LIGHT).state == "on"
    assert len(websocket_tasks()) == 1

    assert await hass.config_entries.async_unload(loaded.entry_id)
    await hass.async_block_till_done()
    assert loaded.state is ConfigEntryState.NOT_LOADED
    assert hass.states.get(LIGHT).state == STATE_UNAVAILABLE
    assert not websocket_tasks()
    await wait_for(hass, lambda: not bridge.sockets)

    # Can be set up again.
    assert await hass.config_entries.async_setup(loaded.entry_id)
    await bridge.wait_connected(2)
    assert hass.states.get(LIGHT).state == "on"


async def test_offline_at_setup(
    hass: HomeAssistant, bridge: FakeBridge, entry: MockConfigEntry
) -> None:
    await bridge.stop()
    assert not await hass.config_entries.async_setup(entry.entry_id)
    assert entry.state is ConfigEntryState.SETUP_RETRY
    assert not websocket_tasks()


async def test_other_bridge_at_address(
    hass: HomeAssistant, bridge: FakeBridge, entry: MockConfigEntry
) -> None:
    bridge.info["id"] = "ffffffffffff"
    assert not await hass.config_entries.async_setup(entry.entry_id)
    assert entry.state is ConfigEntryState.SETUP_RETRY


async def test_unsupported_api(
    hass: HomeAssistant, bridge: FakeBridge, entry: MockConfigEntry
) -> None:
    bridge.info["api"] = 2
    assert not await hass.config_entries.async_setup(entry.entry_id)
    assert entry.state is ConfigEntryState.SETUP_ERROR
    assert entry.error_reason_translation_key == "unsupported_api"


async def test_devices(
    hass: HomeAssistant,
    bridge: FakeBridge,
    loaded: MockConfigEntry,
    device_registry: dr.DeviceRegistry,
) -> None:
    hub = device_registry.async_get_device(identifiers={(DOMAIN, BRIDGE_ID)})
    lamp = device_registry.async_get_device(identifiers={(DOMAIN, LIGHT_1)})
    assert hub.configuration_url == f"http://127.0.0.1:{bridge.port}"
    assert (hub.name, hub.sw_version) == ("BLE Dumblight Bridge", "0.1.0")
    assert lamp.via_device_id == hub.id
    assert (lamp.name, lamp.model, lamp.sw_version) == (
        "Desk sunset",
        "Ctrl_Mini_RGBW",
        "14.01",
    )

    # Renamed in the web page of the bridge.
    bridge.lights[0]["name"] = "Shelf"
    await bridge.push_lights()
    await wait_for(hass, lambda: device_registry.async_get(lamp.id).name == "Shelf")
    bridge.info["name"] = "Studio"
    await bridge.push_info()
    await wait_for(hass, lambda: device_registry.async_get(hub.id).name == "Studio")


async def test_lamps_added_and_deleted(
    hass: HomeAssistant,
    bridge: FakeBridge,
    loaded: MockConfigEntry,
    device_registry: dr.DeviceRegistry,
    entity_registry: er.EntityRegistry,
) -> None:
    bridge.lights.append(make_light(LIGHT_2, "Shelf"))
    await bridge.push_lights()
    await wait_for_state(hass, "light.shelf", "on")
    assert hass.states.get("number.shelf_effect_speed").state == "50"
    assert hass.states.get("button.shelf_identify")
    assert device_registry.async_get_device(identifiers={(DOMAIN, LIGHT_2)})

    shelf = bridge.lights.pop()
    await bridge.push_lights()
    await wait_for(hass, lambda: hass.states.get("light.shelf") is None)
    assert device_registry.async_get_device(identifiers={(DOMAIN, LIGHT_2)}) is None
    assert entity_registry.async_get("light.shelf") is None
    assert hass.states.get("number.shelf_effect_speed") is None
    assert hass.states.get(LIGHT).state == "on"

    # The same lamp can come back.
    bridge.lights.append(shelf)
    await bridge.push_lights()
    await wait_for_state(hass, "light.shelf", "on")


async def test_lamp_deleted_while_home_assistant_was_off(
    hass: HomeAssistant,
    bridge: FakeBridge,
    entry: MockConfigEntry,
    device_registry: dr.DeviceRegistry,
) -> None:
    device_registry.async_get_or_create(
        config_entry_id=entry.entry_id, identifiers={(DOMAIN, LIGHT_2)}
    )
    assert await hass.config_entries.async_setup(entry.entry_id)
    assert device_registry.async_get_device(identifiers={(DOMAIN, LIGHT_2)}) is None
    assert device_registry.async_get_device(identifiers={(DOMAIN, LIGHT_1)})


async def test_lamp_availability(
    hass: HomeAssistant, bridge: FakeBridge, loaded: MockConfigEntry
) -> None:
    bridge.lights[0]["connected"] = False
    await bridge.push_lights()
    await wait_for_state(hass, LIGHT, STATE_UNAVAILABLE)
    assert hass.states.get("number.desk_sunset_effect_speed").state == STATE_UNAVAILABLE
    # The bridge connects to the lamp by itself for this one.
    assert hass.states.get("button.desk_sunset_identify").state != STATE_UNAVAILABLE

    bridge.lights[0]["connected"] = True
    await bridge.push_lights()
    await wait_for_state(hass, LIGHT, "on")


async def test_bridge_goes_away_and_returns(
    hass: HomeAssistant,
    bridge: FakeBridge,
    loaded: MockConfigEntry,
    caplog: pytest.LogCaptureFixture,
) -> None:
    await bridge.stop()
    await wait_for_state(hass, LIGHT, STATE_UNAVAILABLE)
    for entity_id in (
        "button.desk_sunset_identify",
        "button.ble_dumblight_bridge_restart",
        "sensor.ble_dumblight_bridge_last_restart",
    ):
        assert hass.states.get(entity_id).state == STATE_UNAVAILABLE
    await asyncio.sleep(0.2)  # several failed attempts
    assert caplog.text.count("Error requesting BLE Dumblight Bridge data") == 1

    bridge.lights[0]["state"]["on"] = False
    await bridge.start()
    await bridge.wait_connected(2)
    await wait_for_state(hass, LIGHT, "off")
    assert len(websocket_tasks()) == 1


async def test_dropped_connection_does_not_flicker(
    hass: HomeAssistant, bridge: FakeBridge, loaded: MockConfigEntry
) -> None:
    states = record_states(hass, LIGHT)
    bridge.lights[0]["state"]["on"] = False
    await bridge.drop()
    await bridge.wait_connected(2)
    await wait_for_state(hass, LIGHT, "off")
    assert states == ["off"]


async def test_backoff(
    hass: HomeAssistant, bridge: FakeBridge, entry: MockConfigEntry
) -> None:
    """The delay doubles up to its limit, and resets after a stable connection."""
    delays: list[float] = []
    real_sleep = asyncio.sleep
    module = "custom_components.ble_dumblight_bridge.coordinator"

    async def fake_sleep(delay: float) -> None:
        if delay:  # Home Assistant itself uses sleep(0)
            delays.append(delay)
        await real_sleep(0.01)

    with (
        patch(f"{module}.RECONNECT_MIN_DELAY", 1),
        patch(f"{module}.RECONNECT_MAX_DELAY", 60),
        patch(f"{module}.RECONNECT_STABLE_AFTER", 0.3),
        patch(f"{module}.asyncio.sleep", fake_sleep),
    ):
        assert await hass.config_entries.async_setup(entry.entry_id)
        while not bridge.sockets:
            await real_sleep(0.01)
        await bridge.stop()
        while len(delays) < 9:
            await real_sleep(0.01)
        assert delays[:9] == [1, 2, 4, 8, 16, 32, 60, 60, 60]

        await bridge.start()
        while not bridge.sockets:
            await real_sleep(0.01)
        delays.clear()
        await real_sleep(0.4)
        await bridge.drop()
        while not delays:
            await real_sleep(0.01)
        assert delays[0] == 1
        await hass.config_entries.async_unload(entry.entry_id)


async def test_silent_bridge(
    hass: HomeAssistant, bridge: FakeBridge, loaded: MockConfigEntry
) -> None:
    """A silent connection is replaced, and one that never speaks is a failure."""
    bridge.initial_events = False
    loaded.runtime_data.client._silence_timeout = 0.05
    # Wake the pending receive, which still has the default timeout.
    await bridge.push_lights()
    await wait_for_state(hass, LIGHT, STATE_UNAVAILABLE)
    assert bridge.connections >= 2


async def test_other_bridge_takes_over_address(
    hass: HomeAssistant, bridge: FakeBridge, loaded: MockConfigEntry
) -> None:
    bridge.info["id"] = "ffffffffffff"
    await bridge.push_info()
    await wait_for_state(hass, LIGHT, STATE_UNAVAILABLE)


async def test_firmware_update_reloads_effects(
    hass: HomeAssistant, bridge: FakeBridge, loaded: MockConfigEntry
) -> None:
    bridge.effects.append({"id": 39, "name": "New effect"})
    bridge.info["version"] = "0.2.0"
    await bridge.push_info()
    await wait_for(
        hass,
        lambda: "New effect" in hass.states.get(LIGHT).attributes["effect_list"],
    )


async def test_identify_event_is_harmless(
    hass: HomeAssistant,
    bridge: FakeBridge,
    loaded: MockConfigEntry,
    caplog: pytest.LogCaptureFixture,
) -> None:
    caplog.set_level("DEBUG")
    await bridge.push({"type": "identify", "address": "A", "status": "failed"})
    await wait_for(hass, lambda: "Identify A: failed" in caplog.text)
    assert hass.states.get(LIGHT).state == "on"


async def test_last_restart_is_stable(
    hass: HomeAssistant, bridge: FakeBridge, loaded: MockConfigEntry
) -> None:
    entity_id = "sensor.ble_dumblight_bridge_last_restart"
    before = hass.states.get(entity_id).state
    assert datetime.fromisoformat(before)

    bridge.info["uptime"] += 3
    await bridge.push_info()
    bridge.lights[0]["state"]["on"] = False
    await bridge.push_lights()
    await wait_for_state(hass, LIGHT, "off")
    assert hass.states.get(entity_id).state == before

    bridge.info["uptime"] = 2
    await bridge.push_info()
    await wait_for(hass, lambda: hass.states.get(entity_id).state != before)


async def test_info_before_lights_after_outage(
    hass: HomeAssistant, bridge: FakeBridge, loaded: MockConfigEntry
) -> None:
    """Outdated lights are not shown while waiting for the current ones."""
    await bridge.stop()
    await wait_for_state(hass, LIGHT, STATE_UNAVAILABLE)
    bridge.initial_events = False
    await bridge.start()
    await bridge.wait_connected(2)

    bridge.info["name"] = "Studio"
    await bridge.push_info()
    coordinator = loaded.runtime_data
    await wait_for(hass, lambda: coordinator.data.info.name == "Studio")
    assert hass.states.get(LIGHT).state == STATE_UNAVAILABLE

    await bridge.push_lights()
    await wait_for_state(hass, LIGHT, "on")

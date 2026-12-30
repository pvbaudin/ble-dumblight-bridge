"""Tests for the diagnostics."""

from __future__ import annotations

import json

from pytest_homeassistant_custom_component.common import MockConfigEntry

from custom_components.ble_dumblight_bridge.diagnostics import (
    async_get_config_entry_diagnostics,
)
from homeassistant.core import HomeAssistant

from .fake_bridge import BRIDGE_ID, LIGHT_1, FakeBridge, address_of


async def test_diagnostics(
    hass: HomeAssistant, bridge: FakeBridge, loaded: MockConfigEntry
) -> None:
    bridge.info["wifi"]["ssid"] = "MySecretNetwork"
    await loaded.runtime_data.async_refresh()
    result = await async_get_config_entry_diagnostics(hass, loaded)

    text = json.dumps(result)
    for secret in (
        "MySecretNetwork",
        "192.168.1.50",
        "127.0.0.1",
        BRIDGE_ID,
        "a1b2c3",
        LIGHT_1,
        address_of(LIGHT_1),
    ):
        assert secret not in text

    assert result["connected"] is True
    assert result["info"]["version"] == "0.1.0"
    assert result["info"]["wifi"]["rssi"] == -52
    assert result["lights"][0]["model"] == "Ctrl_Mini_RGBW"
    assert result["lights"][0]["state"]["brightness"] == 200
    assert result["effects"][0]["37"] == "Seven color cross fade"

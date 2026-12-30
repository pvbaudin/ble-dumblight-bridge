"""Fixtures."""

from __future__ import annotations

from collections.abc import AsyncGenerator, Generator
from unittest.mock import patch

import pytest
from pytest_homeassistant_custom_component.common import MockConfigEntry

from custom_components.ble_dumblight_bridge.const import DOMAIN
from homeassistant.const import CONF_HOST, CONF_PORT
from homeassistant.core import HomeAssistant

from .fake_bridge import BRIDGE_ID, FakeBridge


@pytest.fixture(autouse=True)
def auto_enable_custom_integrations(enable_custom_integrations: None) -> None:
    """Let Home Assistant load this integration."""


@pytest.fixture(autouse=True)
def fast_reconnect() -> Generator[None]:
    """Do not wait a second between connection attempts."""
    with (
        patch(
            "custom_components.ble_dumblight_bridge.coordinator.RECONNECT_MIN_DELAY",
            0.02,
        ),
        patch(
            "custom_components.ble_dumblight_bridge.coordinator.RECONNECT_MAX_DELAY",
            0.05,
        ),
    ):
        yield


@pytest.fixture
async def bridge(socket_enabled: None) -> AsyncGenerator[FakeBridge]:
    """Run a fake bridge."""
    fake = FakeBridge()
    await fake.start()
    yield fake
    await fake.stop()


@pytest.fixture
def entry(hass: HomeAssistant, bridge: FakeBridge) -> MockConfigEntry:
    """Return a config entry for the fake bridge, not set up yet."""
    config_entry = MockConfigEntry(
        domain=DOMAIN,
        title="BLE Dumblight Bridge",
        unique_id=BRIDGE_ID,
        data={CONF_HOST: "127.0.0.1", CONF_PORT: bridge.port},
    )
    config_entry.add_to_hass(hass)
    return config_entry


@pytest.fixture
async def loaded(
    hass: HomeAssistant, bridge: FakeBridge, entry: MockConfigEntry
) -> MockConfigEntry:
    """Return a config entry that is set up and connected."""
    assert await hass.config_entries.async_setup(entry.entry_id)
    await hass.async_block_till_done()
    await bridge.wait_connected()
    return entry

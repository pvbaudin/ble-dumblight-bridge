"""The BLE Dumblight Bridge integration."""

from __future__ import annotations

from homeassistant.const import CONF_HOST, CONF_PORT, Platform
from homeassistant.core import HomeAssistant
from homeassistant.helpers.aiohttp_client import async_get_clientsession

from .api import DumblightBridgeClient
from .coordinator import DumblightBridgeConfigEntry, DumblightBridgeCoordinator

PLATFORMS = [Platform.BUTTON, Platform.LIGHT, Platform.NUMBER, Platform.SENSOR]


async def async_setup_entry(
    hass: HomeAssistant, entry: DumblightBridgeConfigEntry
) -> bool:
    """Set up a bridge from a config entry."""
    client = DumblightBridgeClient(
        async_get_clientsession(hass), entry.data[CONF_HOST], entry.data[CONF_PORT]
    )
    coordinator = DumblightBridgeCoordinator(hass, entry, client)
    await coordinator.async_config_entry_first_refresh()
    coordinator.async_sync_devices()
    entry.runtime_data = coordinator

    await hass.config_entries.async_forward_entry_setups(entry, PLATFORMS)

    # Cancelled by Home Assistant when the entry is unloaded.
    entry.async_create_background_task(
        hass, coordinator.async_listen(), f"{entry.title} WebSocket"
    )
    return True


async def async_unload_entry(
    hass: HomeAssistant, entry: DumblightBridgeConfigEntry
) -> bool:
    """Unload a config entry."""
    return await hass.config_entries.async_unload_platforms(entry, PLATFORMS)

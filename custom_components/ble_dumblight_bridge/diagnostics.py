"""Diagnostics for the BLE Dumblight Bridge integration."""

from __future__ import annotations

from dataclasses import asdict
from typing import Any

from homeassistant.components.diagnostics import async_redact_data
from homeassistant.const import CONF_HOST
from homeassistant.core import HomeAssistant

from .coordinator import DumblightBridgeConfigEntry

# The ids are MAC addresses, and the default hostname contains a part of one.
TO_REDACT = {CONF_HOST, "address", "hostname", "id", "ip", "ssid"}


async def async_get_config_entry_diagnostics(
    hass: HomeAssistant, entry: DumblightBridgeConfigEntry
) -> dict[str, Any]:
    """Return diagnostics for a config entry."""
    coordinator = entry.runtime_data
    data = coordinator.data
    return {
        "entry": async_redact_data(dict(entry.data), TO_REDACT),
        "connected": coordinator.last_update_success,
        "info": async_redact_data(asdict(data.info), TO_REDACT),
        "lights": [
            async_redact_data(asdict(light) | {"modes": sorted(light.modes)}, TO_REDACT)
            for light in data.lights.values()
        ],
        # In the order of the lights: the ids are MAC addresses.
        "effects": [
            {
                str(effect_id): name
                for effect_id, name in coordinator.effects.get(light_id, {}).items()
            }
            for light_id in data.lights
        ],
    }

"""Keeps the state of one bridge up to date from its WebSocket."""

from __future__ import annotations

import asyncio
from collections.abc import Iterable
from contextlib import aclosing
from dataclasses import dataclass, replace
from datetime import datetime, timedelta
from typing import Never

from homeassistant.config_entries import ConfigEntry
from homeassistant.core import HomeAssistant, callback
from homeassistant.exceptions import ConfigEntryError
from homeassistant.helpers import device_registry as dr
from homeassistant.helpers.update_coordinator import DataUpdateCoordinator, UpdateFailed
from homeassistant.util import dt as dt_util
from homeassistant.util.variance import ignore_variance

from .api import (
    BridgeInfo,
    BridgeLight,
    DumblightBridgeClient,
    DumblightBridgeConnectionError,
    DumblightBridgeError,
    IdentifyEvent,
    InfoEvent,
    LightsEvent,
)
from .const import (
    DOMAIN,
    LOGGER,
    RECONNECT_MAX_DELAY,
    RECONNECT_MIN_DELAY,
    RECONNECT_STABLE_AFTER,
    SUPPORTED_API_VERSION,
)

type DumblightBridgeConfigEntry = ConfigEntry[DumblightBridgeCoordinator]


@dataclass(frozen=True, slots=True, kw_only=True)
class BridgeData:
    """Everything known about a bridge."""

    info: BridgeInfo
    last_restart: datetime
    lights: dict[str, BridgeLight]


class DumblightBridgeCoordinator(DataUpdateCoordinator[BridgeData]):
    """Reads the bridge once at setup, then follows its pushed events."""

    config_entry: DumblightBridgeConfigEntry

    def __init__(
        self,
        hass: HomeAssistant,
        entry: DumblightBridgeConfigEntry,
        client: DumblightBridgeClient,
    ) -> None:
        """Initialize the coordinator."""
        super().__init__(
            hass, LOGGER, config_entry=entry, name=entry.title, update_interval=None
        )
        self.client = client
        # By light id, then by effect id.
        self.effects: dict[str, dict[int, str]] = {}
        # Uptime has a one second resolution and travels with some delay; do not let
        # that move the computed start time around.
        self._last_restart = ignore_variance(
            lambda uptime: dt_util.utcnow() - timedelta(seconds=uptime),
            timedelta(seconds=30),
        )

    async def _async_update_data(self) -> BridgeData:
        """Read the full state over HTTP."""
        try:
            info = await self.client.get_info()
            if info.api != SUPPORTED_API_VERSION:
                raise ConfigEntryError(
                    translation_domain=DOMAIN,
                    translation_key="unsupported_api",
                    translation_placeholders={"version": str(info.api)},
                )
            self._check_identity(info)
            lights = await self.client.get_lights()
            await self._async_load_effects(lights)
        except DumblightBridgeError as err:
            raise UpdateFailed(
                translation_domain=DOMAIN,
                translation_key="cannot_connect",
                translation_placeholders={"error": str(err)},
            ) from err
        return BridgeData(
            info=info,
            last_restart=self._last_restart(info.uptime),
            lights={light.id: light for light in lights},
        )

    def _check_identity(self, info: BridgeInfo) -> None:
        """Make sure the address was not given to another bridge."""
        if info.id != self.config_entry.unique_id:
            raise DumblightBridgeConnectionError(
                f"Another bridge ({info.name}) answers at {self.client.base_url}"
            )

    async def _async_load_effects(self, lights: Iterable[BridgeLight]) -> None:
        """Read the effects of lights that are new here."""
        known = self.effects
        effects: dict[str, dict[int, str]] = {}
        for light in lights:
            if light.id in known:
                effects[light.id] = known[light.id]
            elif "effect" in light.modes:
                effects[light.id] = {
                    effect.id: effect.name
                    for effect in await self.client.get_effects(light.id)
                }
        self.effects = effects

    async def async_listen(self) -> Never:
        """Follow the WebSocket for as long as the config entry is loaded."""
        delay = RECONNECT_MIN_DELAY
        while True:
            started = self.hass.loop.time()
            received = False
            try:
                async with aclosing(self.client.events()) as events:
                    async for event in events:
                        received = True
                        await self._async_handle_event(event)
            except DumblightBridgeError as err:
                if self.hass.loop.time() - started >= RECONNECT_STABLE_AFTER:
                    delay = RECONNECT_MIN_DELAY
                if received and delay == RECONNECT_MIN_DELAY:
                    # A working connection dropped. Try once more before showing
                    # every light as unavailable.
                    LOGGER.debug("Connection to %s lost: %s", self.name, err)
                else:
                    self.async_set_update_error(err)
            await asyncio.sleep(delay)
            delay = min(delay * 2, RECONNECT_MAX_DELAY)

    async def _async_handle_event(
        self, event: LightsEvent | InfoEvent | IdentifyEvent
    ) -> None:
        """Merge an event into the data."""
        match event:
            case LightsEvent(lights):
                await self._async_load_effects(lights)
                self._async_set_data(
                    replace(self.data, lights={light.id: light for light in lights})
                )
            case InfoEvent(info):
                self._check_identity(info)
                if info.version != self.data.info.version:
                    # New firmware may come with different effects.
                    self.effects = {}
                    await self._async_load_effects(self.data.lights.values())
                data = replace(
                    self.data, info=info, last_restart=self._last_restart(info.uptime)
                )
                if self.last_update_success:
                    self._async_set_data(data)
                else:
                    # Reconnecting: the lights are outdated until their own event.
                    self.data = data
            case IdentifyEvent(address, status):
                LOGGER.debug("Identify %s: %s", address, status)

    @callback
    def async_set_light(self, light: BridgeLight) -> None:
        """Store the state returned by a command, ahead of the pushed one."""
        if self.last_update_success and light.id in self.data.lights:
            self._async_set_data(
                replace(self.data, lights={**self.data.lights, light.id: light})
            )

    @callback
    def _async_set_data(self, data: BridgeData) -> None:
        """Publish new data, keeping the device registry in step."""
        previous = self.data
        self.data = data
        if _device_details(previous) != _device_details(data):
            # Devices of new lights must exist before their entities, while those of
            # deleted lights go last, once listeners know the light is gone.
            self._async_create_devices()
            self.async_set_updated_data(data)
            self._async_remove_stale_devices()
        else:
            self.async_set_updated_data(data)

    @callback
    def async_sync_devices(self) -> None:
        """Bring the device registry in line with the current data."""
        self._async_create_devices()
        self._async_remove_stale_devices()

    @callback
    def _async_create_devices(self) -> None:
        """Create or update the devices of the bridge and its lights."""
        registry = dr.async_get(self.hass)
        info = self.data.info
        registry.async_get_or_create(
            config_entry_id=self.config_entry.entry_id,
            identifiers={(DOMAIN, info.id)},
            connections={(dr.CONNECTION_NETWORK_MAC, dr.format_mac(info.id))},
            name=info.name,
            model="ESP32 BLE bridge",
            sw_version=info.version,
            configuration_url=str(self.client.base_url),
        )
        for light in self.data.lights.values():
            registry.async_get_or_create(
                config_entry_id=self.config_entry.entry_id,
                identifiers={(DOMAIN, light.id)},
                connections={(dr.CONNECTION_BLUETOOTH, light.address)},
                name=light.name,
                model=light.model or None,
                sw_version=light.firmware or None,
                via_device=(DOMAIN, info.id),
            )

    @callback
    def _async_remove_stale_devices(self) -> None:
        """Remove the devices of lights that were deleted from the bridge."""
        registry = dr.async_get(self.hass)
        current = {(DOMAIN, self.data.info.id)} | {
            (DOMAIN, light_id) for light_id in self.data.lights
        }
        for device in dr.async_entries_for_config_entry(
            registry, self.config_entry.entry_id
        ):
            if current.isdisjoint(device.identifiers):
                registry.async_update_device(
                    device.id, remove_config_entry_id=self.config_entry.entry_id
                )


def _device_details(data: BridgeData) -> tuple[object, ...]:
    """Return the parts of the data that end up in the device registry."""
    return (
        data.info.name,
        data.info.version,
        {
            (light.id, light.name, light.model, light.firmware)
            for light in data.lights.values()
        },
    )

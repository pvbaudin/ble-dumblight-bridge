"""Button platform: identify a lamp, restart the bridge."""

from __future__ import annotations

from homeassistant.components.button import (
    ButtonDeviceClass,
    ButtonEntity,
    ButtonEntityDescription,
)
from homeassistant.const import EntityCategory
from homeassistant.core import HomeAssistant
from homeassistant.helpers.entity_platform import AddConfigEntryEntitiesCallback

from .coordinator import DumblightBridgeConfigEntry
from .entity import BridgeEntity, LampEntity, async_add_lamp_entities, async_send

PARALLEL_UPDATES = 0

IDENTIFY = ButtonEntityDescription(
    key="identify",
    device_class=ButtonDeviceClass.IDENTIFY,
    entity_category=EntityCategory.CONFIG,
)
RESTART = ButtonEntityDescription(
    key="restart",
    device_class=ButtonDeviceClass.RESTART,
    entity_category=EntityCategory.CONFIG,
)


async def async_setup_entry(
    hass: HomeAssistant,
    entry: DumblightBridgeConfigEntry,
    async_add_entities: AddConfigEntryEntitiesCallback,
) -> None:
    """Set up the buttons."""
    coordinator = entry.runtime_data
    async_add_entities([RestartButton(coordinator, RESTART)])
    async_add_lamp_entities(
        coordinator,
        async_add_entities,
        lambda light_id: [IdentifyButton(coordinator, light_id, IDENTIFY)],
    )


class IdentifyButton(LampEntity, ButtonEntity):
    """Blinks a lamp."""

    @property
    def available(self) -> bool:
        """Return if the button works: the bridge connects to the lamp if needed."""
        return self.reachable

    async def async_press(self) -> None:
        """Blink the lamp."""
        await async_send(self.coordinator.client.identify(self.light.address))


class RestartButton(BridgeEntity, ButtonEntity):
    """Restarts the bridge."""

    async def async_press(self) -> None:
        """Restart the bridge."""
        await async_send(self.coordinator.client.reboot())

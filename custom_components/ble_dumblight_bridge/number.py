"""Number platform: effect speed."""

from __future__ import annotations

from typing import Any

from homeassistant.components.number import (
    NumberEntity,
    NumberEntityDescription,
    NumberMode,
)
from homeassistant.const import PERCENTAGE, EntityCategory
from homeassistant.core import HomeAssistant
from homeassistant.helpers.entity_platform import AddConfigEntryEntitiesCallback

from .coordinator import DumblightBridgeConfigEntry
from .entity import LampEntity, async_add_lamp_entities, async_send

PARALLEL_UPDATES = 0

EFFECT_SPEED = NumberEntityDescription(
    key="effect_speed",
    translation_key="effect_speed",
    entity_category=EntityCategory.CONFIG,
    native_min_value=0,
    native_max_value=100,
    native_step=1,
    native_unit_of_measurement=PERCENTAGE,
    mode=NumberMode.SLIDER,
)


async def async_setup_entry(
    hass: HomeAssistant,
    entry: DumblightBridgeConfigEntry,
    async_add_entities: AddConfigEntryEntitiesCallback,
) -> None:
    """Set up the numbers."""
    coordinator = entry.runtime_data
    async_add_lamp_entities(
        coordinator,
        async_add_entities,
        lambda light_id: (
            [EffectSpeedNumber(coordinator, light_id, EFFECT_SPEED)]
            if "effect" in coordinator.data.lights[light_id].modes
            else []
        ),
    )


class EffectSpeedNumber(LampEntity, NumberEntity):
    """Speed of the effects of a lamp."""

    @property
    def native_value(self) -> int | None:
        """Return the speed."""
        return self.light.state.effect_speed if self.light.state else None

    async def async_set_native_value(self, value: float) -> None:
        """Change the speed."""
        request: dict[str, Any] = {"effect_speed": int(value)}
        if self.light.state and not self.light.state.on:
            # Without this the bridge would turn the lamp on.
            request["on"] = False
        self.coordinator.async_set_light(
            await async_send(
                self.coordinator.client.set_light_state(self.light.id, request)
            )
        )

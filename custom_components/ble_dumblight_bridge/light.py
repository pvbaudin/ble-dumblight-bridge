"""Light platform: one light per lamp."""

from __future__ import annotations

from typing import Any

from homeassistant.components.light import (
    ATTR_BRIGHTNESS,
    ATTR_EFFECT,
    ATTR_RGB_COLOR,
    ATTR_TRANSITION,
    ATTR_WHITE,
    EFFECT_OFF,
    ColorMode,
    LightEntity,
    LightEntityFeature,
)
from homeassistant.core import HomeAssistant
from homeassistant.exceptions import ServiceValidationError
from homeassistant.helpers.entity_platform import AddConfigEntryEntitiesCallback

from .const import DOMAIN, MAX_TRANSITION
from .coordinator import DumblightBridgeConfigEntry
from .entity import LampEntity, async_add_lamp_entities, async_send

PARALLEL_UPDATES = 0

_COLOR_MODES = {
    "rgb": ColorMode.RGB,
    "white": ColorMode.WHITE,
    # Home Assistant's way to say that only the brightness of an effect can change.
    "effect": ColorMode.BRIGHTNESS,
}


async def async_setup_entry(
    hass: HomeAssistant,
    entry: DumblightBridgeConfigEntry,
    async_add_entities: AddConfigEntryEntitiesCallback,
) -> None:
    """Set up the lights."""
    coordinator = entry.runtime_data
    async_add_lamp_entities(
        coordinator,
        async_add_entities,
        lambda light_id: [LampLight(coordinator, light_id)],
    )


class LampLight(LampEntity, LightEntity):
    """A sunset lamp."""

    _attr_name = None
    _attr_translation_key = "lamp"
    _attr_supported_color_modes = {ColorMode.RGB, ColorMode.WHITE}
    _attr_supported_features = LightEntityFeature.EFFECT | LightEntityFeature.TRANSITION

    @property
    def is_on(self) -> bool | None:
        """Return if the lamp is on, or None before its first report."""
        return self.light.state.on if self.light.state else None

    @property
    def brightness(self) -> int | None:
        """Return the brightness. The lamp remembers it while it is off."""
        return self.light.state.brightness if self.light.state else None

    @property
    def color_mode(self) -> ColorMode | None:
        """Return the active color mode."""
        if self.light.state is None:
            return None
        return _COLOR_MODES.get(self.light.state.mode, ColorMode.UNKNOWN)

    @property
    def rgb_color(self) -> tuple[int, int, int] | None:
        """Return the color at full brightness."""
        return self.light.state.rgb if self.light.state else None

    @property
    def effect_list(self) -> list[str]:
        """Return the effects, and the entry that stops them."""
        return [EFFECT_OFF, *self.coordinator.effects.values()]

    @property
    def effect(self) -> str | None:
        """Return the running effect."""
        if self.light.state is None:
            return None
        effect = self.light.state.effect
        if effect is None:
            return EFFECT_OFF
        return self.coordinator.effects.get(effect, str(effect))

    async def async_turn_on(self, **kwargs: Any) -> None:
        """Turn on or change the lamp, always with a single request."""
        request: dict[str, Any] = {"on": True}
        brightness = kwargs.get(ATTR_BRIGHTNESS)
        effect = kwargs.get(ATTR_EFFECT)

        # The bridge accepts only one of effect, white and rgb. Scenes send
        # "effect: off" next to a color, in which case the color is what counts.
        if effect is not None and effect != EFFECT_OFF:
            request["effect"] = self._effect_id(effect)
        elif ATTR_WHITE in kwargs:
            request["white"] = True
            # For Home Assistant the value of "white" is the brightness.
            brightness = kwargs[ATTR_WHITE]
        elif ATTR_RGB_COLOR in kwargs:
            request["rgb"] = list(kwargs[ATTR_RGB_COLOR])
        elif (
            effect == EFFECT_OFF
            and (state := self.light.state)
            and state.mode == "effect"
        ):
            request["rgb"] = list(state.rgb)

        if brightness is not None:
            request["brightness"] = brightness
        await self._async_set_state(request, kwargs)

    async def async_turn_off(self, **kwargs: Any) -> None:
        """Turn off the lamp."""
        await self._async_set_state({"on": False}, kwargs)

    async def _async_set_state(
        self, request: dict[str, Any], kwargs: dict[str, Any]
    ) -> None:
        if ATTR_TRANSITION in kwargs:
            request["transition"] = min(kwargs[ATTR_TRANSITION], MAX_TRANSITION)
        self.coordinator.async_set_light(
            await async_send(
                self.coordinator.client.set_light_state(self.light.id, request)
            )
        )

    def _effect_id(self, name: str) -> int:
        for effect_id, effect_name in self.coordinator.effects.items():
            if effect_name == name:
                return effect_id
        raise ServiceValidationError(
            translation_domain=DOMAIN,
            translation_key="unknown_effect",
            translation_placeholders={"effect": name},
        )

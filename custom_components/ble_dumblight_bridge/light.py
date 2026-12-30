"""Light platform: one light per lamp."""

from __future__ import annotations

from typing import Any

from homeassistant.components.light import (
    ATTR_BRIGHTNESS,
    ATTR_COLOR_TEMP_KELVIN,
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

from .const import DOMAIN, MAX_KELVIN, MAX_TRANSITION, MIN_KELVIN
from .coordinator import DumblightBridgeConfigEntry
from .entity import LampEntity, async_add_lamp_entities, async_send

PARALLEL_UPDATES = 0

_COLOR_MODES = {
    "rgb": ColorMode.RGB,
    "white": ColorMode.WHITE,
    "color_temp": ColorMode.COLOR_TEMP,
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
    """A lamp."""

    _attr_name = None
    _attr_translation_key = "lamp"
    _attr_min_color_temp_kelvin = MIN_KELVIN
    _attr_max_color_temp_kelvin = MAX_KELVIN

    @property
    def supported_color_modes(self) -> set[ColorMode]:
        """Return what this model can do."""
        modes = {
            color_mode
            for mode, color_mode in _COLOR_MODES.items()
            if mode in self.light.modes
        }
        # Home Assistant allows white only next to colors.
        return modes if modes - {ColorMode.WHITE} else {ColorMode.BRIGHTNESS}

    @property
    def supported_features(self) -> LightEntityFeature:
        """Return if this model has effects and fades."""
        features = LightEntityFeature(0)
        if "effect" in self.light.modes:
            features |= LightEntityFeature.EFFECT
        if self.light.fades:
            features |= LightEntityFeature.TRANSITION
        return features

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
        mode = _COLOR_MODES.get(self.light.state.mode)
        # For effects this is Home Assistant's way to say that only their brightness
        # can change.
        return mode if mode in self.supported_color_modes else ColorMode.BRIGHTNESS

    @property
    def rgb_color(self) -> tuple[int, int, int] | None:
        """Return the color at full brightness."""
        return self.light.state.rgb if self.light.state else None

    @property
    def color_temp_kelvin(self) -> int | None:
        """Return the color temperature of white."""
        return self.light.state.color_temp if self.light.state else None

    @property
    def _effects(self) -> dict[int, str]:
        return self.coordinator.effects.get(self.light.id, {})

    @property
    def effect_list(self) -> list[str] | None:
        """Return the effects, and the entry that stops them."""
        if "effect" not in self.light.modes:
            return None
        # A light with nothing but effects cannot stop them.
        stop = [EFFECT_OFF] if self.light.modes - {"effect"} else []
        return [*stop, *self._effects.values()]

    @property
    def effect(self) -> str | None:
        """Return the running effect."""
        if self.light.state is None or "effect" not in self.light.modes:
            return None
        effect = self.light.state.effect
        if effect is None:
            return EFFECT_OFF
        return self._effects.get(effect, str(effect))

    async def async_turn_on(self, **kwargs: Any) -> None:
        """Turn on or change the lamp, always with a single request."""
        request: dict[str, Any] = {"on": True}
        brightness = kwargs.get(ATTR_BRIGHTNESS)
        effect = kwargs.get(ATTR_EFFECT)

        # The bridge accepts only one of effect, white, color_temp and rgb. Scenes send
        # "effect: off" next to a color, in which case the color is what counts.
        if effect is not None and effect != EFFECT_OFF:
            request["effect"] = self._effect_id(effect)
        elif ATTR_WHITE in kwargs:
            request["white"] = True
            # For Home Assistant the value of "white" is the brightness.
            brightness = kwargs[ATTR_WHITE]
        elif ATTR_RGB_COLOR in kwargs:
            request["rgb"] = list(kwargs[ATTR_RGB_COLOR])
        elif ATTR_COLOR_TEMP_KELVIN in kwargs:
            request["color_temp"] = kwargs[ATTR_COLOR_TEMP_KELVIN]
        elif (
            effect == EFFECT_OFF
            and (state := self.light.state)
            and state.mode == "effect"
        ):
            if "rgb" in self.light.modes:
                request["rgb"] = list(state.rgb)
            elif self.light.modes - {"effect"}:
                request["white"] = True

        if brightness is not None:
            request["brightness"] = brightness
        await self._async_set_state(request, kwargs)

    async def async_turn_off(self, **kwargs: Any) -> None:
        """Turn off the lamp."""
        await self._async_set_state({"on": False}, kwargs)

    async def _async_set_state(
        self, request: dict[str, Any], kwargs: dict[str, Any]
    ) -> None:
        if ATTR_TRANSITION in kwargs and self.light.fades:
            request["transition"] = min(kwargs[ATTR_TRANSITION], MAX_TRANSITION)
        self.coordinator.async_set_light(
            await async_send(
                self.coordinator.client.set_light_state(self.light.id, request)
            )
        )

    def _effect_id(self, name: str) -> int:
        for effect_id, effect_name in self._effects.items():
            if effect_name == name:
                return effect_id
        raise ServiceValidationError(
            translation_domain=DOMAIN,
            translation_key="unknown_effect",
            translation_placeholders={"effect": name},
        )

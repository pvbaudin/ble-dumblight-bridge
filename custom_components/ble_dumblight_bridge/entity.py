"""Base entities for the BLE Dumblight Bridge integration."""

from __future__ import annotations

from collections.abc import Awaitable, Callable, Iterable

from homeassistant.core import callback
from homeassistant.exceptions import HomeAssistantError
from homeassistant.helpers.device_registry import DeviceInfo
from homeassistant.helpers.entity import Entity, EntityDescription
from homeassistant.helpers.entity_platform import AddConfigEntryEntitiesCallback
from homeassistant.helpers.update_coordinator import CoordinatorEntity

from .api import (
    BridgeLight,
    BusyError,
    DumblightBridgeConnectionError,
    DumblightBridgeError,
    LightOfflineError,
    NotFoundError,
)
from .const import DOMAIN
from .coordinator import DumblightBridgeCoordinator

# First match wins.
_ERROR_TRANSLATION_KEYS: tuple[tuple[type[DumblightBridgeError], str], ...] = (
    (LightOfflineError, "light_offline"),
    (NotFoundError, "light_not_found"),
    (BusyError, "busy"),
    (DumblightBridgeConnectionError, "cannot_connect"),
    (DumblightBridgeError, "request_failed"),
)


async def async_send[T](request: Awaitable[T]) -> T:
    """Await a request to the bridge, translating its errors for the user."""
    try:
        return await request
    except DumblightBridgeError as err:
        raise HomeAssistantError(
            translation_domain=DOMAIN,
            translation_key=next(
                key for kind, key in _ERROR_TRANSLATION_KEYS if isinstance(err, kind)
            ),
            translation_placeholders={"error": str(err)},
        ) from err


class BridgeEntity(CoordinatorEntity[DumblightBridgeCoordinator]):
    """An entity of the bridge itself."""

    _attr_has_entity_name = True

    def __init__(
        self, coordinator: DumblightBridgeCoordinator, description: EntityDescription
    ) -> None:
        """Initialize the entity."""
        super().__init__(coordinator)
        bridge_id = coordinator.data.info.id
        self.entity_description = description
        self._attr_unique_id = f"{bridge_id}_{description.key}"
        self._attr_device_info = DeviceInfo(identifiers={(DOMAIN, bridge_id)})


class LampEntity(CoordinatorEntity[DumblightBridgeCoordinator]):
    """An entity of a light that was added to the bridge."""

    _attr_has_entity_name = True

    def __init__(
        self,
        coordinator: DumblightBridgeCoordinator,
        light_id: str,
        description: EntityDescription | None = None,
    ) -> None:
        """Initialize the entity."""
        super().__init__(coordinator)
        # Last known description of the light, kept when it is deleted.
        self.light: BridgeLight = coordinator.data.lights[light_id]
        self._attr_unique_id = light_id
        if description is not None:
            self.entity_description = description
            self._attr_unique_id = f"{light_id}_{description.key}"
        self._attr_device_info = DeviceInfo(identifiers={(DOMAIN, light_id)})

    @property
    def reachable(self) -> bool:
        """Return if the bridge is reachable and still knows the light."""
        return super().available and self.light.id in self.coordinator.data.lights

    @property
    def available(self) -> bool:
        """Return if the light can be controlled."""
        return self.reachable and self.light.connected

    @callback
    def _handle_coordinator_update(self) -> None:
        self.light = self.coordinator.data.lights.get(self.light.id, self.light)
        super()._handle_coordinator_update()


@callback
def async_add_lamp_entities(
    coordinator: DumblightBridgeCoordinator,
    async_add_entities: AddConfigEntryEntitiesCallback,
    create: Callable[[str], Iterable[Entity]],
) -> None:
    """Add entities for the current lights, and for each light added later."""
    known: set[str] = set()

    @callback
    def add_new() -> None:
        nonlocal known
        current = set(coordinator.data.lights)
        new = current - known
        known = current
        if new:
            async_add_entities(
                [entity for light_id in sorted(new) for entity in create(light_id)]
            )

    coordinator.config_entry.async_on_unload(coordinator.async_add_listener(add_new))
    add_new()

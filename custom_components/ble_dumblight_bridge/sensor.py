"""Sensor platform: diagnostics of the bridge and its lamps."""

from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass
from datetime import datetime

from homeassistant.components.sensor import (
    SensorDeviceClass,
    SensorEntity,
    SensorEntityDescription,
    SensorStateClass,
)
from homeassistant.const import SIGNAL_STRENGTH_DECIBELS_MILLIWATT, EntityCategory
from homeassistant.core import HomeAssistant
from homeassistant.helpers.entity_platform import AddConfigEntryEntitiesCallback

from .coordinator import BridgeData, DumblightBridgeConfigEntry
from .entity import BridgeEntity, LampEntity, async_add_lamp_entities

PARALLEL_UPDATES = 0


@dataclass(frozen=True, kw_only=True)
class BridgeSensorDescription(SensorEntityDescription):
    """Describes a sensor of the bridge."""

    value_fn: Callable[[BridgeData], int | datetime | None]


BRIDGE_SENSORS = (
    BridgeSensorDescription(
        key="wifi_signal",
        translation_key="wifi_signal",
        device_class=SensorDeviceClass.SIGNAL_STRENGTH,
        native_unit_of_measurement=SIGNAL_STRENGTH_DECIBELS_MILLIWATT,
        state_class=SensorStateClass.MEASUREMENT,
        entity_category=EntityCategory.DIAGNOSTIC,
        entity_registry_enabled_default=False,
        # The bridge reports 0 when it is not connected to a network.
        value_fn=lambda data: data.info.wifi.rssi or None,
    ),
    BridgeSensorDescription(
        key="last_restart",
        translation_key="last_restart",
        device_class=SensorDeviceClass.TIMESTAMP,
        entity_category=EntityCategory.DIAGNOSTIC,
        value_fn=lambda data: data.last_restart,
    ),
)

BLE_SIGNAL = SensorEntityDescription(
    key="ble_signal",
    translation_key="ble_signal",
    device_class=SensorDeviceClass.SIGNAL_STRENGTH,
    native_unit_of_measurement=SIGNAL_STRENGTH_DECIBELS_MILLIWATT,
    state_class=SensorStateClass.MEASUREMENT,
    entity_category=EntityCategory.DIAGNOSTIC,
    entity_registry_enabled_default=False,
)


async def async_setup_entry(
    hass: HomeAssistant,
    entry: DumblightBridgeConfigEntry,
    async_add_entities: AddConfigEntryEntitiesCallback,
) -> None:
    """Set up the sensors."""
    coordinator = entry.runtime_data
    async_add_entities(
        BridgeSensor(coordinator, description) for description in BRIDGE_SENSORS
    )
    async_add_lamp_entities(
        coordinator,
        async_add_entities,
        lambda light_id: [BleSignalSensor(coordinator, light_id, BLE_SIGNAL)],
    )


class BridgeSensor(BridgeEntity, SensorEntity):
    """A sensor of the bridge."""

    entity_description: BridgeSensorDescription

    @property
    def native_value(self) -> int | datetime | None:
        """Return the value."""
        return self.entity_description.value_fn(self.coordinator.data)


class BleSignalSensor(LampEntity, SensorEntity):
    """Strength of the Bluetooth link between the bridge and a lamp."""

    @property
    def native_value(self) -> int | None:
        """Return the signal strength."""
        return self.light.rssi or None

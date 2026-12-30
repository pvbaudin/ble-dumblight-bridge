"""Constants for the BLE Dumblight Bridge integration."""

from __future__ import annotations

import logging
from typing import Final

DOMAIN: Final = "ble_dumblight_bridge"
LOGGER = logging.getLogger(__package__)

SUPPORTED_API_VERSION: Final = 1

# Longest fade the bridge accepts, in seconds.
MIN_KELVIN = 2700
MAX_KELVIN = 6500
MAX_TRANSITION: Final = 600

# WebSocket reconnect delays, in seconds.
RECONNECT_MIN_DELAY: Final = 1.0
RECONNECT_MAX_DELAY: Final = 60.0
# A connection that lived this long resets the reconnect delay.
RECONNECT_STABLE_AFTER: Final = 30.0

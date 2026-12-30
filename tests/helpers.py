"""Test helpers."""

from __future__ import annotations

import asyncio
from collections.abc import Callable

from homeassistant.core import HomeAssistant

LIGHT = "light.desk_sunset"


async def wait_for(hass: HomeAssistant, condition: Callable[[], object]) -> None:
    """Wait until something pushed over a real socket has taken effect."""
    async with asyncio.timeout(5):
        while not condition():
            await asyncio.sleep(0.005)
    await hass.async_block_till_done()


async def wait_for_state(hass: HomeAssistant, entity_id: str, state: str) -> None:
    """Wait for the state of an entity."""

    def reached() -> bool:
        current = hass.states.get(entity_id)
        return current is not None and current.state == state

    await wait_for(hass, reached)

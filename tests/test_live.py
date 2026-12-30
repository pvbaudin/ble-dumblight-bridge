"""The integration in a real Home Assistant core against a real bridge and lamp.

BRIDGE_HOST=192.168.1.50 .venv/bin/python -m pytest tests/test_live.py --no-cov

The bridge needs at least one connected lamp. Its colour changes while this runs.
"""

import asyncio
import os

import aiohttp
import pytest

from custom_components.ble_dumblight_bridge.const import DOMAIN
from homeassistant.config_entries import SOURCE_USER, ConfigEntryState
from homeassistant.const import STATE_OFF, STATE_ON
from homeassistant.core import HomeAssistant
from homeassistant.data_entry_flow import FlowResultType
from homeassistant.helpers import entity_registry as er

HOST = os.environ.get("BRIDGE_HOST")
pytestmark = pytest.mark.skipif(not HOST, reason="BRIDGE_HOST is not set")


@pytest.fixture(autouse=True)
def allow_network(socket_enabled: None) -> None:
    """The test harness blocks sockets by default."""


async def test_live_bridge(hass: HomeAssistant) -> None:
    """Add the bridge, drive a lamp through services, follow outside changes, unload."""
    import pytest_socket

    pytest_socket.socket_allow_hosts([HOST.rsplit(":", 1)[0]], allow_unix_socket=True)

    flow = await hass.config_entries.flow.async_init(
        DOMAIN, context={"source": SOURCE_USER}
    )
    result = await hass.config_entries.flow.async_configure(
        flow["flow_id"], {"host": HOST}
    )
    assert result["type"] is FlowResultType.CREATE_ENTRY, result
    await hass.async_block_till_done(wait_background_tasks=False)
    entry = result["result"]
    assert entry.state is ConfigEntryState.LOADED

    lamp = next(x for x in entry.runtime_data.data.lights.values() if x.connected)
    entity_id = er.async_get(hass).async_get_entity_id("light", DOMAIN, lamp.id)
    assert entity_id

    async def turn(service: str, **data) -> None:
        await hass.services.async_call(
            "light", service, {"entity_id": entity_id, **data}, blocking=True
        )

    async def expect(check, seconds: float = 4) -> None:
        for _ in range(int(seconds * 10)):
            if check(hass.states.get(entity_id)):
                return
            await asyncio.sleep(0.1)
        pytest.fail(f"unexpected state {hass.states.get(entity_id)}")

    await turn("turn_on", rgb_color=[0, 255, 0], brightness=255)
    await expect(
        lambda s: s.state == STATE_ON and s.attributes["rgb_color"] == (0, 255, 0)
    )
    await turn("turn_on", brightness=100, transition=1)
    await asyncio.sleep(2.2)  # past the fade: the lamp's own report has been adopted
    await expect(lambda s: s.attributes["brightness"] == 100)

    await turn("turn_on", white=180)
    await expect(lambda s: s.attributes["color_mode"] == "white")
    await turn("turn_on", effect="Seven color cross fade")
    await expect(lambda s: s.attributes["effect"] == "Seven color cross fade")
    await turn("turn_off")
    await expect(lambda s: s.state == STATE_OFF)
    await asyncio.sleep(1.5)
    await expect(lambda s: s.state == STATE_OFF)

    # Somebody uses the bridge's own page: Home Assistant has to follow.
    async with (
        aiohttp.ClientSession() as session,
        session.post(
            f"http://{HOST}/api/lights/{lamp.id}/state",
            json={"rgb": [255, 80, 0], "brightness": 150},
        ) as response,
    ):
        assert response.status == 202
    await expect(
        lambda s: (
            s.state == STATE_ON
            and s.attributes["rgb_color"] == (255, 80, 0)
            and s.attributes["brightness"] == 150
        )
    )

    assert await hass.config_entries.async_unload(entry.entry_id)
    await hass.async_block_till_done()
    assert entry.state is ConfigEntryState.NOT_LOADED

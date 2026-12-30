"""Tests for the API client."""

from __future__ import annotations

import ast
from collections.abc import AsyncGenerator
from contextlib import aclosing
from pathlib import Path

import aiohttp
import pytest

from custom_components.ble_dumblight_bridge import api
from custom_components.ble_dumblight_bridge.api import (
    BusyError,
    DumblightBridgeApiError,
    DumblightBridgeClient,
    DumblightBridgeConnectionError,
    DumblightBridgeResponseError,
    Effect,
    IdentifyEvent,
    InfoEvent,
    LightOfflineError,
    LightsEvent,
    NotFoundError,
)

from .fake_bridge import LIGHT_1, FakeBridge, make_light

STATE_PATH = f"/api/lights/{LIGHT_1}/state"


@pytest.fixture
async def session(socket_enabled: None) -> AsyncGenerator[aiohttp.ClientSession]:
    async with aiohttp.ClientSession() as client_session:
        yield client_session


@pytest.fixture
def client(bridge: FakeBridge, session: aiohttp.ClientSession) -> DumblightBridgeClient:
    return DumblightBridgeClient(session, "127.0.0.1", bridge.port)


def test_no_home_assistant_import() -> None:
    tree = ast.parse(Path(api.__file__).read_text(encoding="utf-8"))
    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            assert not any(a.name.startswith("homeassistant") for a in node.names)
        elif isinstance(node, ast.ImportFrom):
            assert node.level == 0
            assert not (node.module or "").startswith("homeassistant")


async def test_reads(client: DumblightBridgeClient) -> None:
    info = await client.get_info()
    assert info.id == "a0a3b3a1b2c3"
    assert info.wifi.rssi == -52
    assert (await client.get_effects(LIGHT_1))[0] == Effect(
        id=37, name="Seven color cross fade"
    )
    (light,) = await client.get_lights()
    assert light.address == "08:B6:1F:0A:1B:2C"
    assert light.state
    assert light.state.rgb == (255, 80, 0)


async def test_firmware_0_1(bridge: FakeBridge, client: DumblightBridgeClient) -> None:
    """It has one model, and does not describe what that can do."""
    bridge.old = True
    for key in ("modes", "fades", "tested"):
        del bridge.lights[0][key]
    (light,) = await client.get_lights()
    assert light.modes == {"rgb", "white", "effect"}
    assert light.fades
    assert light.tested
    assert len(await client.get_effects(LIGHT_1)) == 2


async def test_light_without_state(
    bridge: FakeBridge, client: DumblightBridgeClient
) -> None:
    bridge.lights = [make_light(state=None, model="", firmware="", connected=False)]
    (light,) = await client.get_lights()
    assert light.state is None


async def test_writes(bridge: FakeBridge, client: DumblightBridgeClient) -> None:
    """The fake answers 415 without a JSON content type, also to an empty body."""
    light = await client.set_light_state(LIGHT_1, {"on": True, "brightness": 10})
    assert light.state
    assert light.state.brightness == 10
    await client.identify("08:B6:1F:0A:1B:2C")
    await client.reboot()
    assert bridge.requests == [
        ("POST", STATE_PATH, {"on": True, "brightness": 10}),
        ("POST", "/api/identify", {"address": "08:B6:1F:0A:1B:2C"}),
        ("POST", "/api/reboot", None),
    ]


@pytest.mark.parametrize(
    ("status", "code", "error"),
    [
        (400, "bad_request", DumblightBridgeApiError),
        (404, "not_found", NotFoundError),
        (409, "busy", BusyError),
        (503, "offline", LightOfflineError),
    ],
)
async def test_api_errors(
    bridge: FakeBridge,
    client: DumblightBridgeClient,
    status: int,
    code: str,
    error: type[DumblightBridgeApiError],
) -> None:
    bridge.overrides[STATE_PATH] = (status, {"error": code, "message": "Nope"})
    with pytest.raises(DumblightBridgeApiError, match="Nope") as caught:
        await client.set_light_state(LIGHT_1, {"on": True})
    assert type(caught.value) is error
    assert (caught.value.status, caught.value.code) == (status, code)


@pytest.mark.parametrize("body", ["<html>", "[]"])
async def test_error_without_contract_body(
    bridge: FakeBridge, client: DumblightBridgeClient, body: str
) -> None:
    bridge.overrides["/api/info"] = (500, body)
    with pytest.raises(DumblightBridgeApiError) as caught:
        await client.get_info()
    assert (caught.value.status, caught.value.code) == (500, "unknown")


@pytest.mark.parametrize("body", ["<html>", "[]", "{}", "null"])
async def test_malformed_responses(
    bridge: FakeBridge, client: DumblightBridgeClient, body: str
) -> None:
    for path in (
        "/api/info",
        f"/api/lights/{LIGHT_1}/effects",
        "/api/lights",
        STATE_PATH,
    ):
        bridge.overrides[path] = (200, body)
    with pytest.raises(DumblightBridgeResponseError):
        await client.get_info()
    with pytest.raises(DumblightBridgeResponseError):
        await client.get_effects(LIGHT_1)
    with pytest.raises(DumblightBridgeResponseError):
        await client.get_lights()
    with pytest.raises(DumblightBridgeResponseError):
        await client.set_light_state(LIGHT_1, {"on": True})


async def test_unreachable(bridge: FakeBridge, client: DumblightBridgeClient) -> None:
    await bridge.stop()
    with pytest.raises(DumblightBridgeConnectionError):
        await client.get_info()
    with pytest.raises(DumblightBridgeConnectionError):
        await anext(client.events())


async def test_timeout(bridge: FakeBridge, session: aiohttp.ClientSession) -> None:
    bridge.delay = 0.3
    client = DumblightBridgeClient(
        session, "127.0.0.1", bridge.port, request_timeout=0.05
    )
    with pytest.raises(DumblightBridgeConnectionError, match="Timeout"):
        await client.get_info()
    with pytest.raises(DumblightBridgeConnectionError, match="Timeout"):
        await anext(client.events())


async def test_events(
    bridge: FakeBridge, client: DumblightBridgeClient, caplog: pytest.LogCaptureFixture
) -> None:
    async with aclosing(client.events()) as events:
        assert isinstance(await anext(events), LightsEvent)
        assert isinstance(await anext(events), InfoEvent)
        await bridge.wait_connected()

        # Unused types, broken frames and binary frames are skipped.
        await bridge.push({"type": "scan", "scanning": False, "devices": []})
        await bridge.push({"type": "from_the_future"})
        await bridge.push("not json")
        await bridge.push({"type": "lights", "lights": [{"id": "x"}]})
        for socket in bridge.sockets:
            await socket.send_bytes(b"\0")
        await bridge.push({"type": "identify", "address": "A", "status": "done"})
        assert await anext(events) == IdentifyEvent("A", "done")
        assert caplog.text.count("Ignoring an event") == 2

        await bridge.drop()
        with pytest.raises(DumblightBridgeConnectionError, match="closed"):
            await anext(events)
    assert bridge.origins == [None]


async def test_silence(bridge: FakeBridge, session: aiohttp.ClientSession) -> None:
    bridge.initial_events = False
    client = DumblightBridgeClient(
        session, "127.0.0.1", bridge.port, silence_timeout=0.05
    )
    with pytest.raises(DumblightBridgeConnectionError, match="Nothing received"):
        await anext(client.events())


def test_silence_default() -> None:
    assert api.SILENCE_TIMEOUT == 75

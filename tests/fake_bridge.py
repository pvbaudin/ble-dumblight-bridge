"""An in-process bridge that implements the parts of docs/API.md used here."""

from __future__ import annotations

import asyncio
from copy import deepcopy
from typing import Any

from aiohttp import WSCloseCode, web
from aiohttp.test_utils import TestServer

BRIDGE_ID = "a0a3b3a1b2c3"
LIGHT_1 = "08b61f0a1b2c"
LIGHT_2 = "08b61f0a1b2d"


def address_of(light_id: str) -> str:
    return ":".join(light_id[i : i + 2] for i in range(0, 12, 2)).upper()


def make_light(light_id: str = LIGHT_1, name: str = "Desk sunset", **changes: Any):
    return {
        "id": light_id,
        "address": address_of(light_id),
        "name": name,
        "model": "Ctrl_Mini_RGBW",
        "product_id": 39,
        "firmware": "14.01",
        "ble_version": 5,
        "tested": True,
        "modes": ["rgb", "white", "effect"],
        "fades": True,
        "connected": True,
        "rssi": -48,
        "state": {
            "on": True,
            "mode": "rgb",
            "brightness": 200,
            "rgb": [255, 80, 0],
            "effect": None,
            "effect_speed": 50,
        },
    } | changes


class FakeBridge:
    """The bridge. Tests change its attributes, then push."""

    def __init__(self) -> None:
        self.info: dict[str, Any] = {
            "id": BRIDGE_ID,
            "name": "BLE Dumblight Bridge",
            "version": "0.1.0",
            "api": 1,
            "hostname": "ble-dumblight-bridge-a1b2c3",
            "max_lights": 4,
            "uptime": 1234,
            "free_heap": 120000,
            "min_free_heap": 90000,
            "reset_reason": "poweron",
            "wifi": {
                "mode": "sta",
                "connected": True,
                "ssid": "Home",
                "ip": "192.168.1.50",
                "rssi": -52,
            },
        }
        self.lights: list[dict[str, Any]] = [make_light()]
        self.effects = [
            {"id": 37, "name": "Seven color cross fade"},
            {"id": 38, "name": "Red gradual change"},
        ]
        # Successful mutating requests, as (method, path, body).
        self.requests: list[tuple[str, str, Any]] = []
        # Path to (status, body): overrides the answer to a request.
        self.overrides: dict[str, tuple[int, Any]] = {}
        self.delay = 0.0
        # Firmware 0.1: one model, one list of effects.
        self.old = False
        self.sockets: set[web.WebSocketResponse] = set()
        self.connections = 0
        self.initial_events = True
        self.origins: list[str | None] = []

        app = web.Application(middlewares=[self._middleware])
        app.add_routes(
            [
                web.get("/api/info", self._get_info),
                web.get("/api/effects", self._get_effects),
                web.get("/api/lights/{id}/effects", self._get_light_effects),
                web.get("/api/lights", self._get_lights),
                web.post("/api/lights/{id}/state", self._post_state),
                web.post("/api/identify", self._post_identify),
                web.post("/api/reboot", self._post_reboot),
                web.get("/api/ws", self._websocket),
            ]
        )
        self._app = app
        self._server: TestServer | None = None
        self.port = 0
        self._stopping = False

    async def start(self) -> None:
        self._stopping = False
        self._server = TestServer(self._app, host="127.0.0.1", port=self.port)
        await self._server.start_server()
        assert self._server.port
        self.port = self._server.port

    async def stop(self) -> None:
        self._stopping = True
        await self.drop()
        if self._server:
            await self._server.close()

    async def drop(self) -> None:
        """Close all WebSocket connections."""
        for socket in list(self.sockets):
            await socket.close(code=WSCloseCode.GOING_AWAY)

    async def push(self, event: dict[str, Any] | str) -> None:
        for socket in list(self.sockets):
            if isinstance(event, str):
                await socket.send_str(event)
            else:
                await socket.send_json(event)

    async def push_lights(self) -> None:
        await self.push({"type": "lights", "lights": self.lights})

    async def push_info(self) -> None:
        await self.push({"type": "info", "info": self.info})

    async def wait_connected(self, connections: int = 1) -> None:
        """Wait until this many WebSocket connections were made in total."""
        async with asyncio.timeout(5):
            while self.connections < connections or not self.sockets:
                await asyncio.sleep(0.005)

    @staticmethod
    def _error(status: int, code: str) -> web.Response:
        return web.json_response(
            {"error": code, "message": f"Error {code}"}, status=status
        )

    @web.middleware
    async def _middleware(self, request: web.Request, handler) -> web.StreamResponse:
        if self.delay:
            await asyncio.sleep(self.delay)
        if (
            request.method in ("POST", "PATCH", "DELETE")
            and request.headers.get("Content-Type") != "application/json"
        ):
            return self._error(415, "content_type")
        if override := self.overrides.get(request.path):
            status, body = override
            if isinstance(body, str):
                return web.Response(status=status, text=body)
            return web.json_response(body, status=status)
        return await handler(request)

    async def _get_info(self, _: web.Request) -> web.Response:
        return web.json_response(self.info)

    async def _get_effects(self, _: web.Request) -> web.Response:
        return web.json_response({"effects": self.effects})

    async def _get_light_effects(self, request: web.Request) -> web.Response:
        if self.old:
            return self._error(404, "not_found")
        return await self._get_effects(request)

    async def _get_lights(self, _: web.Request) -> web.Response:
        return web.json_response({"lights": self.lights})

    async def _post_state(self, request: web.Request) -> web.Response:
        body = await request.json()
        light = next(
            (item for item in self.lights if item["id"] == request.match_info["id"]),
            None,
        )
        if light is None:
            return self._error(404, "not_found")
        if not light["connected"]:
            return self._error(503, "offline")
        if not body or len({"rgb", "white", "color_temp", "effect"} & set(body)) > 1:
            return self._error(400, "bad_request")
        self.requests.append((request.method, request.path, deepcopy(body)))

        state = light["state"]
        state["on"] = body.get("on", True)
        for key in ("brightness", "effect_speed"):
            state[key] = body.get(key, state[key])
        if "rgb" in body:
            state |= {"mode": "rgb", "rgb": body["rgb"], "effect": None}
        elif "white" in body:
            state |= {
                "mode": "color_temp" if "color_temp" in light["modes"] else "white",
                "effect": None,
            }
        elif "color_temp" in body:
            state |= {
                "mode": "color_temp",
                "color_temp": body["color_temp"],
                "effect": None,
            }
        elif "effect" in body:
            state |= {"mode": "effect", "effect": body["effect"]}
        return web.json_response(light, status=202)

    async def _post_identify(self, request: web.Request) -> web.Response:
        self.requests.append((request.method, request.path, await request.json()))
        return web.json_response({"status": "started"}, status=202)

    async def _post_reboot(self, request: web.Request) -> web.Response:
        body = await request.text()
        self.requests.append((request.method, request.path, body or None))
        return web.json_response({"status": "rebooting"}, status=202)

    async def _websocket(self, request: web.Request) -> web.WebSocketResponse:
        self.origins.append(request.headers.get("Origin"))
        socket = web.WebSocketResponse()
        await socket.prepare(request)
        if self.initial_events:
            await socket.send_json({"type": "lights", "lights": self.lights})
            await socket.send_json({"type": "info", "info": self.info})
        self.sockets.add(socket)
        self.connections += 1
        if self._stopping:
            # Connected while stop() was closing the others: the server would wait
            # for this one for a minute.
            await socket.close()
        try:
            async for _ in socket:
                pass
        finally:
            self.sockets.discard(socket)
        return socket

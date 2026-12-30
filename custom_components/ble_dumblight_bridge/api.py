"""Client for the BLE Dumblight Bridge HTTP and WebSocket API (see docs/API.md).

This module knows nothing about Home Assistant.
"""

from __future__ import annotations

import asyncio
from collections.abc import AsyncIterator, Mapping
from dataclasses import dataclass
import json
import logging
from typing import Any, Self

import aiohttp
from yarl import URL

_LOGGER = logging.getLogger(__name__)

DEFAULT_PORT = 80
REQUEST_TIMEOUT = 10.0
# The bridge sends an "info" event every 30 s, so a longer silence means a dead link.
SILENCE_TIMEOUT = 75.0
WS_CLOSE_TIMEOUT = 2.0
# The ESP32 has few sockets, and one is held by the WebSocket.
MAX_CONCURRENT_REQUESTS = 2


class DumblightBridgeError(Exception):
    """Base class for all errors raised by this module."""


class DumblightBridgeConnectionError(DumblightBridgeError):
    """The bridge could not be reached, or the connection was lost."""


class DumblightBridgeResponseError(DumblightBridgeError):
    """The bridge sent something that does not follow the API contract."""


class DumblightBridgeApiError(DumblightBridgeError):
    """The bridge refused a request."""

    def __init__(self, status: int, code: str, message: str) -> None:
        """Store the HTTP status and the error body."""
        super().__init__(f"{message} ({code}, HTTP {status})")
        self.status = status
        self.code = code
        self.message = message


class LightOfflineError(DumblightBridgeApiError):
    """The light is not currently connected to the bridge."""


class NotFoundError(DumblightBridgeApiError):
    """Unknown light or route."""


class BusyError(DumblightBridgeApiError):
    """Another operation is in progress."""


_ERRORS_BY_CODE: dict[str, type[DumblightBridgeApiError]] = {
    "offline": LightOfflineError,
    "not_found": NotFoundError,
    "busy": BusyError,
}


@dataclass(frozen=True, slots=True, kw_only=True)
class WifiInfo:
    """Wi-Fi status of the bridge."""

    mode: str
    connected: bool
    ssid: str
    ip: str
    rssi: int

    @classmethod
    def from_dict(cls, data: Mapping[str, Any]) -> Self:
        """Build from the JSON object."""
        return cls(
            mode=str(data["mode"]),
            connected=bool(data["connected"]),
            ssid=str(data["ssid"]),
            ip=str(data["ip"]),
            rssi=int(data["rssi"]),
        )


@dataclass(frozen=True, slots=True, kw_only=True)
class BridgeInfo:
    """Description and health of the bridge."""

    id: str
    name: str
    version: str
    api: int
    hostname: str
    max_lights: int
    uptime: int
    free_heap: int
    min_free_heap: int
    reset_reason: str
    wifi: WifiInfo

    @classmethod
    def from_dict(cls, data: Mapping[str, Any]) -> Self:
        """Build from the JSON object."""
        return cls(
            id=str(data["id"]).lower(),
            name=str(data["name"]),
            version=str(data["version"]),
            api=int(data["api"]),
            hostname=str(data["hostname"]),
            max_lights=int(data["max_lights"]),
            uptime=int(data["uptime"]),
            free_heap=int(data["free_heap"]),
            min_free_heap=int(data["min_free_heap"]),
            reset_reason=str(data["reset_reason"]),
            wifi=WifiInfo.from_dict(data["wifi"]),
        )


@dataclass(frozen=True, slots=True, kw_only=True)
class LightState:
    """Last state reported by a light."""

    on: bool
    mode: str
    brightness: int
    rgb: tuple[int, int, int]
    effect: int | None
    effect_speed: int
    color_temp: int | None

    @classmethod
    def from_dict(cls, data: Mapping[str, Any]) -> Self:
        """Build from the JSON object."""
        red, green, blue = data["rgb"]
        effect = data["effect"]
        return cls(
            on=bool(data["on"]),
            mode=str(data["mode"]),
            brightness=int(data["brightness"]),
            rgb=(int(red), int(green), int(blue)),
            effect=None if effect is None else int(effect),
            effect_speed=int(data["effect_speed"]),
            color_temp=data.get("color_temp"),
        )


@dataclass(frozen=True, slots=True, kw_only=True)
class BridgeLight:
    """A light that was added to the bridge."""

    id: str
    address: str
    name: str
    model: str
    product_id: int | None
    firmware: str
    ble_version: int | None
    connected: bool
    rssi: int | None
    modes: frozenset[str]
    fades: bool
    tested: bool
    state: LightState | None

    @classmethod
    def from_dict(cls, data: Mapping[str, Any]) -> Self:
        """Build from the JSON object."""
        state = data["state"]
        return cls(
            id=str(data["id"]),
            address=str(data["address"]),
            name=str(data["name"]),
            model=str(data["model"]),
            product_id=data["product_id"],
            firmware=str(data["firmware"]),
            ble_version=data["ble_version"],
            connected=bool(data["connected"]),
            rssi=data["rssi"],
            # Firmware 0.1 has none of these, and supports a single model.
            modes=frozenset(data.get("modes", ("rgb", "white", "effect"))),
            fades=bool(data.get("fades", True)),
            tested=bool(data.get("tested", True)),
            state=None if state is None else LightState.from_dict(state),
        )


@dataclass(frozen=True, slots=True, kw_only=True)
class Effect:
    """An effect built into the lights."""

    id: int
    name: str

    @classmethod
    def from_dict(cls, data: Mapping[str, Any]) -> Self:
        """Build from the JSON object."""
        return cls(id=int(data["id"]), name=str(data["name"]))


@dataclass(frozen=True, slots=True)
class LightsEvent:
    """Full list of lights, pushed by the bridge."""

    lights: tuple[BridgeLight, ...]


@dataclass(frozen=True, slots=True)
class InfoEvent:
    """Bridge information, pushed by the bridge."""

    info: BridgeInfo


@dataclass(frozen=True, slots=True)
class IdentifyEvent:
    """Progress of an identify request."""

    address: str
    status: str


type BridgeEvent = LightsEvent | InfoEvent | IdentifyEvent


def parse_event(text: str) -> BridgeEvent | None:
    """Parse a WebSocket frame. Returns None for event types that are not used here."""
    try:
        data = json.loads(text)
        match data["type"]:
            case "lights":
                return LightsEvent(
                    tuple(BridgeLight.from_dict(item) for item in data["lights"])
                )
            case "info":
                return InfoEvent(BridgeInfo.from_dict(data["info"]))
            case "identify":
                return IdentifyEvent(str(data["address"]), str(data["status"]))
    except (KeyError, TypeError, ValueError) as err:
        raise DumblightBridgeResponseError(f"Malformed event: {err!r}") from err
    return None


class DumblightBridgeClient:
    """Talks to one bridge."""

    def __init__(
        self,
        session: aiohttp.ClientSession,
        host: str,
        port: int = DEFAULT_PORT,
        *,
        request_timeout: float = REQUEST_TIMEOUT,
        silence_timeout: float = SILENCE_TIMEOUT,
    ) -> None:
        """Initialize the client. The caller owns the session."""
        self._session = session
        self._timeout = aiohttp.ClientTimeout(total=request_timeout)
        self._request_timeout = request_timeout
        self._silence_timeout = silence_timeout
        self._slots = asyncio.Semaphore(MAX_CONCURRENT_REQUESTS)
        self.base_url = URL.build(scheme="http", host=host, port=port)

    async def get_info(self) -> BridgeInfo:
        """Return the bridge information."""
        data = await self._request("GET", "info")
        try:
            return BridgeInfo.from_dict(data)
        except (KeyError, TypeError, ValueError) as err:
            raise DumblightBridgeResponseError(f"Malformed info: {err!r}") from err

    async def get_effects(self, light_id: str) -> list[Effect]:
        """Return the effects of a light."""
        try:
            data = await self._request("GET", f"lights/{light_id}/effects")
        except NotFoundError:
            # Firmware 0.1 has one list for all lights.
            data = await self._request("GET", "effects")
        try:
            return [Effect.from_dict(item) for item in data["effects"]]
        except (KeyError, TypeError, ValueError) as err:
            raise DumblightBridgeResponseError(f"Malformed effects: {err!r}") from err

    async def get_lights(self) -> list[BridgeLight]:
        """Return the lights added to the bridge."""
        data = await self._request("GET", "lights")
        try:
            return [BridgeLight.from_dict(item) for item in data["lights"]]
        except (KeyError, TypeError, ValueError) as err:
            raise DumblightBridgeResponseError(f"Malformed lights: {err!r}") from err

    async def set_light_state(
        self, light_id: str, state: Mapping[str, Any]
    ) -> BridgeLight:
        """Send a StateRequest and return the light with its expected new state."""
        data = await self._request("POST", f"lights/{light_id}/state", state)
        try:
            return BridgeLight.from_dict(data)
        except (KeyError, TypeError, ValueError) as err:
            raise DumblightBridgeResponseError(f"Malformed light: {err!r}") from err

    async def identify(self, address: str) -> None:
        """Blink a light."""
        await self._request("POST", "identify", {"address": address})

    async def reboot(self) -> None:
        """Restart the bridge."""
        await self._request("POST", "reboot")

    async def _request(
        self, method: str, path: str, body: Mapping[str, Any] | None = None
    ) -> Any:
        """Send a request and return the decoded JSON body."""
        # The bridge answers 415 to a mutating request without this header, even
        # when there is no body.
        headers = {} if method == "GET" else {"Content-Type": "application/json"}
        try:
            async with (
                self._slots,
                self._session.request(
                    method,
                    self.base_url / "api" / path,
                    data=None if body is None else json.dumps(body).encode(),
                    headers=headers,
                    timeout=self._timeout,
                ) as response,
            ):
                status = response.status
                raw = await response.read()
        except TimeoutError as err:
            raise DumblightBridgeConnectionError(
                f"Timeout talking to {self.base_url}"
            ) from err
        except (aiohttp.ClientError, OSError) as err:
            raise DumblightBridgeConnectionError(
                f"Error talking to {self.base_url}: {err}"
            ) from err

        try:
            data = json.loads(raw)
        except ValueError as err:
            if 200 <= status < 300:
                raise DumblightBridgeResponseError(
                    f"{method} {path} did not return JSON"
                ) from err
            data = None

        if 200 <= status < 300:
            return data
        if not isinstance(data, dict):
            data = {}
        code = str(data.get("error", "unknown"))
        raise _ERRORS_BY_CODE.get(code, DumblightBridgeApiError)(
            status, code, str(data.get("message") or f"HTTP {status}")
        )

    async def events(self) -> AsyncIterator[BridgeEvent]:
        """Connect to the WebSocket and yield events.

        Never returns normally: raises DumblightBridgeConnectionError when the
        connection cannot be made, is lost, or stays silent for too long.
        Close the iterator (contextlib.aclosing) to release the connection.
        """
        try:
            async with asyncio.timeout(self._request_timeout):
                websocket = await self._session.ws_connect(
                    self.base_url / "api" / "ws",
                    timeout=aiohttp.ClientWSTimeout(ws_close=WS_CLOSE_TIMEOUT),
                )
        except TimeoutError as err:
            raise DumblightBridgeConnectionError(
                f"Timeout connecting to {self.base_url}"
            ) from err
        except (aiohttp.ClientError, OSError) as err:
            raise DumblightBridgeConnectionError(
                f"Error connecting to {self.base_url}: {err}"
            ) from err

        try:
            while True:
                try:
                    message = await websocket.receive(timeout=self._silence_timeout)
                except TimeoutError as err:
                    raise DumblightBridgeConnectionError(
                        f"Nothing received for {self._silence_timeout:g} s"
                    ) from err
                if message.type is not aiohttp.WSMsgType.TEXT:
                    if message.type is aiohttp.WSMsgType.BINARY:
                        continue
                    raise DumblightBridgeConnectionError(
                        "The bridge closed the connection"
                    )
                try:
                    event = parse_event(message.data)
                except DumblightBridgeResponseError as err:
                    _LOGGER.warning("Ignoring an event from %s: %s", self.base_url, err)
                    continue
                if event is not None:
                    yield event
        finally:
            await websocket.close()

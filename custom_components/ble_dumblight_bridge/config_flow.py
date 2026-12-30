"""Config flow for the BLE Dumblight Bridge integration."""

from __future__ import annotations

from collections.abc import Mapping
from typing import Any

import voluptuous as vol
from yarl import URL

from homeassistant.config_entries import ConfigFlow, ConfigFlowResult
from homeassistant.const import CONF_HOST, CONF_PORT
from homeassistant.helpers.aiohttp_client import async_get_clientsession
from homeassistant.helpers.service_info.zeroconf import ZeroconfServiceInfo

from .api import (
    DEFAULT_PORT,
    BridgeInfo,
    DumblightBridgeClient,
    DumblightBridgeConnectionError,
    DumblightBridgeError,
)
from .const import DOMAIN, LOGGER, SUPPORTED_API_VERSION

USER_SCHEMA = vol.Schema({vol.Required(CONF_HOST): str})


class FlowError(Exception):
    """A problem to show to the user."""

    def __init__(self, key: str) -> None:
        """Store the translation key."""
        super().__init__(key)
        self.key = key


def parse_address(text: str) -> dict[str, Any]:
    """Split what the user typed (host, host:port or a URL) into host and port."""
    text = text.strip()
    if text.count(":") > 1 and "/" not in text and "[" not in text:
        text = f"[{text}]"  # bare IPv6 address
    try:
        url = URL(text if "://" in text else f"http://{text}")
        host, port = url.host, url.port
    except ValueError:
        host = port = None
    if not host or any(char.isspace() for char in host):
        raise FlowError("invalid_host")
    return {CONF_HOST: host, CONF_PORT: port or DEFAULT_PORT}


def format_address(data: Mapping[str, Any]) -> str:
    """Return host and port the way the user would type them."""
    host, port = data[CONF_HOST], data[CONF_PORT]
    if port == DEFAULT_PORT:
        return host
    return f"[{host}]:{port}" if ":" in host else f"{host}:{port}"


class DumblightBridgeConfigFlow(ConfigFlow, domain=DOMAIN):
    """Handle a config flow."""

    VERSION = 1

    def __init__(self) -> None:
        """Initialize the flow."""
        self._address: dict[str, Any] = {}
        self._name = ""

    async def _async_get_info(self, address: Mapping[str, Any]) -> BridgeInfo:
        """Read the bridge information, or raise FlowError."""
        client = DumblightBridgeClient(
            async_get_clientsession(self.hass), address[CONF_HOST], address[CONF_PORT]
        )
        try:
            info = await client.get_info()
        except DumblightBridgeConnectionError as err:
            LOGGER.debug("Cannot connect: %s", err)
            raise FlowError("cannot_connect") from err
        except DumblightBridgeError as err:
            LOGGER.debug("Not a bridge: %s", err)
            raise FlowError("not_a_bridge") from err
        if info.api != SUPPORTED_API_VERSION:
            raise FlowError("unsupported_api")
        return info

    async def async_step_user(
        self, user_input: dict[str, Any] | None = None
    ) -> ConfigFlowResult:
        """Handle a host typed by the user."""
        errors: dict[str, str] = {}
        if user_input is not None:
            try:
                address = parse_address(user_input[CONF_HOST])
                info = await self._async_get_info(address)
            except FlowError as err:
                errors["base"] = err.key
            else:
                await self.async_set_unique_id(info.id, raise_on_progress=False)
                self._abort_if_unique_id_configured(updates=address)
                return self.async_create_entry(title=info.name, data=address)
        return self.async_show_form(
            step_id="user",
            data_schema=self.add_suggested_values_to_schema(USER_SCHEMA, user_input),
            errors=errors,
        )

    async def async_step_zeroconf(
        self, discovery_info: ZeroconfServiceInfo
    ) -> ConfigFlowResult:
        """Handle a bridge found on the network."""
        bridge_id = discovery_info.properties.get("id")
        if not bridge_id:
            return self.async_abort(reason="not_a_bridge")
        self._address = {
            CONF_HOST: discovery_info.host,
            CONF_PORT: discovery_info.port or DEFAULT_PORT,
        }
        await self.async_set_unique_id(bridge_id.lower())
        self._abort_if_unique_id_configured(updates=self._address)

        try:
            info = await self._async_get_info(self._address)
        except FlowError as err:
            return self.async_abort(reason=err.key)
        if info.id != self.unique_id:
            return self.async_abort(reason="wrong_device")
        self._name = info.name
        self.context["title_placeholders"] = {"name": info.name}
        return await self.async_step_zeroconf_confirm()

    async def async_step_zeroconf_confirm(
        self, user_input: dict[str, Any] | None = None
    ) -> ConfigFlowResult:
        """Ask the user to confirm a discovered bridge."""
        if user_input is not None:
            return self.async_create_entry(title=self._name, data=self._address)
        self._set_confirm_only()
        return self.async_show_form(
            step_id="zeroconf_confirm",
            description_placeholders={
                "name": self._name,
                "host": format_address(self._address),
            },
        )

    async def async_step_reconfigure(
        self, user_input: dict[str, Any] | None = None
    ) -> ConfigFlowResult:
        """Change the address of a bridge."""
        entry = self._get_reconfigure_entry()
        errors: dict[str, str] = {}
        if user_input is not None:
            try:
                address = parse_address(user_input[CONF_HOST])
                info = await self._async_get_info(address)
            except FlowError as err:
                errors["base"] = err.key
            else:
                await self.async_set_unique_id(info.id, raise_on_progress=False)
                self._abort_if_unique_id_mismatch(reason="wrong_device")
                return self.async_update_reload_and_abort(entry, data_updates=address)
        return self.async_show_form(
            step_id="reconfigure",
            data_schema=self.add_suggested_values_to_schema(
                USER_SCHEMA, user_input or {CONF_HOST: format_address(entry.data)}
            ),
            errors=errors,
            description_placeholders={"name": entry.title},
        )

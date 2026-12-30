"""Tests for the config flow."""

from __future__ import annotations

from ipaddress import ip_address
from typing import Any

import pytest
from pytest_homeassistant_custom_component.common import MockConfigEntry

from custom_components.ble_dumblight_bridge.config_flow import (
    FlowError,
    format_address,
    parse_address,
)
from custom_components.ble_dumblight_bridge.const import DOMAIN
from homeassistant.config_entries import SOURCE_USER, SOURCE_ZEROCONF
from homeassistant.const import CONF_HOST, CONF_PORT
from homeassistant.core import HomeAssistant
from homeassistant.data_entry_flow import FlowResultType
from homeassistant.helpers.service_info.zeroconf import ZeroconfServiceInfo

from .fake_bridge import BRIDGE_ID, FakeBridge


def discovery(port: int, **properties: Any) -> ZeroconfServiceInfo:
    return ZeroconfServiceInfo(
        ip_address=ip_address("127.0.0.1"),
        ip_addresses=[ip_address("127.0.0.1")],
        port=port,
        hostname="ble-dumblight-bridge-a1b2c3.local.",
        type="_dumblight._tcp.local.",
        name="BLE Dumblight Bridge._dumblight._tcp.local.",
        properties={"id": BRIDGE_ID, "name": "BLE Dumblight Bridge", "api": "1"}
        | properties,
    )


@pytest.fixture
def old_entry(hass: HomeAssistant) -> MockConfigEntry:
    """Return an entry of the bridge with an outdated address."""
    entry = MockConfigEntry(
        domain=DOMAIN,
        title="BLE Dumblight Bridge",
        unique_id=BRIDGE_ID,
        data={CONF_HOST: "127.0.0.1", CONF_PORT: 1},
    )
    entry.add_to_hass(hass)
    return entry


@pytest.mark.parametrize(
    ("text", "host", "port"),
    [
        ("192.168.1.50", "192.168.1.50", 80),
        (
            " ble-dumblight-bridge-a1b2c3.local ",
            "ble-dumblight-bridge-a1b2c3.local",
            80,
        ),
        ("http://192.168.1.50/", "192.168.1.50", 80),
        ("192.168.1.50:8080", "192.168.1.50", 8080),
        ("fd00::1", "fd00::1", 80),
        ("[fd00::1]:81", "fd00::1", 81),
    ],
)
def test_parse_address(text: str, host: str, port: int) -> None:
    address = parse_address(text)
    assert address == {CONF_HOST: host, CONF_PORT: port}
    assert parse_address(format_address(address)) == address


@pytest.mark.parametrize("text", ["", "http://", "a b", "host:port", "host:99999"])
def test_parse_invalid_address(text: str) -> None:
    with pytest.raises(FlowError, match="invalid_host"):
        parse_address(text)


async def test_user(hass: HomeAssistant, bridge: FakeBridge) -> None:
    result = await hass.config_entries.flow.async_init(
        DOMAIN, context={"source": SOURCE_USER}
    )
    assert result["type"] is FlowResultType.FORM
    assert result["errors"] == {}

    result = await hass.config_entries.flow.async_configure(
        result["flow_id"], {CONF_HOST: f"127.0.0.1:{bridge.port}"}
    )
    assert result["type"] is FlowResultType.CREATE_ENTRY
    assert result["title"] == "BLE Dumblight Bridge"
    assert result["data"] == {CONF_HOST: "127.0.0.1", CONF_PORT: bridge.port}
    assert result["result"].unique_id == BRIDGE_ID


@pytest.mark.parametrize(
    ("case", "error"),
    [
        ("offline", "cannot_connect"),
        ("invalid", "invalid_host"),
        ("other_device", "not_a_bridge"),
        ("new_api", "unsupported_api"),
    ],
)
async def test_user_errors_then_recovery(
    hass: HomeAssistant, bridge: FakeBridge, case: str, error: str
) -> None:
    host = f"127.0.0.1:{bridge.port}"
    if case == "offline":
        await bridge.stop()
    elif case == "other_device":
        bridge.overrides["/api/info"] = (200, "<html>")
    elif case == "new_api":
        bridge.info["api"] = 2

    result = await hass.config_entries.flow.async_init(
        DOMAIN,
        context={"source": SOURCE_USER},
        data={CONF_HOST: "a b" if case == "invalid" else host},
    )
    assert result["type"] is FlowResultType.FORM
    assert result["errors"] == {"base": error}

    if case == "offline":
        await bridge.start()
    bridge.overrides.clear()
    bridge.info["api"] = 1
    result = await hass.config_entries.flow.async_configure(
        result["flow_id"], {CONF_HOST: host}
    )
    assert result["type"] is FlowResultType.CREATE_ENTRY


async def test_user_already_configured_updates_host(
    hass: HomeAssistant, bridge: FakeBridge, old_entry: MockConfigEntry
) -> None:
    result = await hass.config_entries.flow.async_init(
        DOMAIN,
        context={"source": SOURCE_USER},
        data={CONF_HOST: f"127.0.0.1:{bridge.port}"},
    )
    assert result["type"] is FlowResultType.ABORT
    assert result["reason"] == "already_configured"
    assert old_entry.data[CONF_PORT] == bridge.port


async def test_zeroconf(hass: HomeAssistant, bridge: FakeBridge) -> None:
    bridge.info["name"] = "Studio bridge"
    result = await hass.config_entries.flow.async_init(
        DOMAIN, context={"source": SOURCE_ZEROCONF}, data=discovery(bridge.port)
    )
    assert result["type"] is FlowResultType.FORM
    assert result["step_id"] == "zeroconf_confirm"
    assert result["description_placeholders"] == {
        "name": "Studio bridge",
        "host": f"127.0.0.1:{bridge.port}",
    }
    (flow,) = hass.config_entries.flow.async_progress()
    assert flow["context"]["title_placeholders"] == {"name": "Studio bridge"}

    # A second announcement does not start a second flow.
    duplicate = await hass.config_entries.flow.async_init(
        DOMAIN, context={"source": SOURCE_ZEROCONF}, data=discovery(bridge.port)
    )
    assert duplicate["reason"] == "already_in_progress"

    result = await hass.config_entries.flow.async_configure(result["flow_id"], {})
    assert result["type"] is FlowResultType.CREATE_ENTRY
    assert result["title"] == "Studio bridge"
    assert result["data"] == {CONF_HOST: "127.0.0.1", CONF_PORT: bridge.port}
    assert result["result"].unique_id == BRIDGE_ID


async def test_zeroconf_updates_host(
    hass: HomeAssistant, bridge: FakeBridge, old_entry: MockConfigEntry
) -> None:
    result = await hass.config_entries.flow.async_init(
        DOMAIN,
        context={"source": SOURCE_ZEROCONF},
        data=discovery(bridge.port, id=BRIDGE_ID.upper()),
    )
    assert result["type"] is FlowResultType.ABORT
    assert result["reason"] == "already_configured"
    assert old_entry.data[CONF_PORT] == bridge.port


@pytest.mark.parametrize(
    ("properties", "info", "reason"),
    [
        ({"id": None}, {}, "not_a_bridge"),
        ({"id": "ffffffffffff"}, {}, "wrong_device"),
        ({}, {"api": 2}, "unsupported_api"),
    ],
)
async def test_zeroconf_aborts(
    hass: HomeAssistant,
    bridge: FakeBridge,
    properties: dict[str, Any],
    info: dict[str, Any],
    reason: str,
) -> None:
    bridge.info |= info
    result = await hass.config_entries.flow.async_init(
        DOMAIN,
        context={"source": SOURCE_ZEROCONF},
        data=discovery(bridge.port, **properties),
    )
    assert result["type"] is FlowResultType.ABORT
    assert result["reason"] == reason


async def test_zeroconf_cannot_connect(hass: HomeAssistant, bridge: FakeBridge) -> None:
    await bridge.stop()
    result = await hass.config_entries.flow.async_init(
        DOMAIN, context={"source": SOURCE_ZEROCONF}, data=discovery(bridge.port)
    )
    assert result["type"] is FlowResultType.ABORT
    assert result["reason"] == "cannot_connect"


async def test_reconfigure(
    hass: HomeAssistant, bridge: FakeBridge, old_entry: MockConfigEntry
) -> None:
    result = await old_entry.start_reconfigure_flow(hass)
    assert result["type"] is FlowResultType.FORM
    assert result["step_id"] == "reconfigure"

    result = await hass.config_entries.flow.async_configure(
        result["flow_id"], {CONF_HOST: "a b"}
    )
    assert result["errors"] == {"base": "invalid_host"}

    result = await hass.config_entries.flow.async_configure(
        result["flow_id"], {CONF_HOST: f"127.0.0.1:{bridge.port}"}
    )
    assert result["type"] is FlowResultType.ABORT
    assert result["reason"] == "reconfigure_successful"
    assert old_entry.data == {CONF_HOST: "127.0.0.1", CONF_PORT: bridge.port}


async def test_reconfigure_wrong_device(
    hass: HomeAssistant, bridge: FakeBridge, old_entry: MockConfigEntry
) -> None:
    bridge.info["id"] = "ffffffffffff"
    result = await old_entry.start_reconfigure_flow(hass)
    result = await hass.config_entries.flow.async_configure(
        result["flow_id"], {CONF_HOST: f"127.0.0.1:{bridge.port}"}
    )
    assert result["type"] is FlowResultType.ABORT
    assert result["reason"] == "wrong_device"
    assert old_entry.data[CONF_PORT] == 1

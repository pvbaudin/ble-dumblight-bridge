#include "device.h"

#include <stdio.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"

#define NS "device"

device_t g_device;

void device_init(void)
{
    uint8_t m[6];
    ESP_ERROR_CHECK(esp_read_mac(m, ESP_MAC_WIFI_STA));
    snprintf(g_device.id, sizeof(g_device.id), "%02x%02x%02x%02x%02x%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
    snprintf(g_device.hostname, sizeof(g_device.hostname), "ble-dumblight-bridge-%02x%02x%02x", m[3], m[4], m[5]);
    snprintf(g_device.ap_ssid, sizeof(g_device.ap_ssid), "BLE-Dumblight-Bridge-%02X%02X%02X", m[3], m[4], m[5]);
    strlcpy(g_device.name, "BLE Dumblight Bridge", sizeof(g_device.name));
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof(g_device.name);
        nvs_get_str(h, "name", g_device.name, &n);
        uint8_t hue = 0;
        nvs_get_u8(h, "hue", &hue);
        g_device.hue = hue;
        nvs_close(h);
    }
}

void device_set_name(const char *name)
{
    strlcpy(g_device.name, name, sizeof(g_device.name));
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_str(h, "name", name) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

void device_set_hue(bool on)
{
    g_device.hue = on;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_u8(h, "hue", on) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

const char *device_version(void) { return esp_app_get_description()->version; }

const char *device_reset_reason(void)
{
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "poweron";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "brownout";
    default: return "other";
    }
}

static void restart(void *arg) { esp_restart(); }

void device_restart_soon(void)
{
    static esp_timer_handle_t t;
    const esp_timer_create_args_t a = {.callback = restart, .name = "restart"};
    if (!t && esp_timer_create(&a, &t) == ESP_OK) esp_timer_start_once(t, 1000 * 1000);
}

void device_factory_reset(void)
{
    ESP_LOGW("device", "factory reset");
    nvs_flash_deinit();
    nvs_flash_erase();
    device_restart_soon();
}

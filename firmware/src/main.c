#include "ble_manager.h"
#include "console.h"
#include "device.h"
#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "http_api.h"
#include "hue_ssdp.h"
#include "mdns_service.h"
#include "nvs_flash.h"
#include "wifi_manager.h"

static const char *TAG = "main";

#define BOOT_BUTTON GPIO_NUM_0
#define PORTAL_HOLD_S 3 /* on release: reopen the setup portal, keeping everything */
#define RESET_HOLD_S 10
#define HEALTHY_AFTER_S 30

static void on_ble(ble_evt_t evt, const char *id, ident_status_t status)
{
    switch (evt) {
    case BLE_EVT_LIGHTS: http_push_lights(); break;
    case BLE_EVT_SCAN: http_push_scan(); break;
    case BLE_EVT_IDENTIFY: http_push_identify(id, status); break;
    }
}

/* A freshly updated firmware must prove itself: up for a while, web server running and, if a network is
 * configured, reachable. Until then a reset boots the previous one. */
static void confirm_update(void)
{
    static bool done;
    if (done || esp_timer_get_time() < HEALTHY_AFTER_S * 1000000LL) return;
    wifi_status_t w;
    wifi_status(&w);
    if (wifi_provisioned() && !w.connected) return;
    esp_ota_mark_app_valid_cancel_rollback();
    done = true;
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    device_init();
    ESP_LOGI(TAG, "%s %s, %s", g_device.name, device_version(), g_device.hostname);

    ESP_ERROR_CHECK(ble_manager_start(on_ble));
    ESP_ERROR_CHECK(wifi_start(g_device.hostname, g_device.ap_ssid, http_push_info));
    ESP_ERROR_CHECK(mdns_service_start());
    ESP_ERROR_CHECK(http_api_start());
    ESP_ERROR_CHECK_WITHOUT_ABORT(hue_ssdp_update());
    console_start();
    ESP_LOGI(TAG, "ready");

    gpio_set_direction(BOOT_BUTTON, GPIO_MODE_INPUT);
    gpio_set_pull_mode(BOOT_BUTTON, GPIO_PULLUP_ONLY);
    for (int held = 0;; vTaskDelay(pdMS_TO_TICKS(1000))) {
        bool down = gpio_get_level(BOOT_BUTTON) == 0;
        if (!down && held >= PORTAL_HOLD_S && held < RESET_HOLD_S) wifi_open_portal();
        held = down ? held + 1 : 0;
        if (held == RESET_HOLD_S) device_factory_reset();
        confirm_update();
    }
}

#include "console.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ble_manager.h"
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "ping/ping_sock.h"
#include "usb_tunnel.h"
#include "wifi_manager.h"

static const char HELP[] =
    "scan | found | lights | blink ID | add ID [name] | remove ID | on ID [fade s] | off ID [fade s]\n"
    "rgb ID R G B [fade s] | white ID | bri ID 1-255 [fade s] | effect ID N [speed] | raw ID HEX | drop ID | trace 0|1 | "
    "wifi [SSID PASSWORD | forget] | networks | portal | ping IP | mute | unmute | restart\n";

static void show_light(const light_view_t *v)
{
    printf("%s '%s' product=0x%02x fw=%02X.%02X ble=%d connected=%d rssi=%d known=%d on=%d mode=%d bri=%d "
           "rgb=%d,%d,%d effect=%d speed=%d\n",
           v->id, v->name, v->dev.product_id, v->dev.fw_version, v->dev.led_version, v->dev.ble_version, v->connected, v->rssi,
           v->state.known, v->state.on, v->state.mode, v->state.brightness, v->state.r, v->state.g, v->state.b,
           v->state.effect, v->state.effect_speed);
}

static void set_fade(light_req_t *r, const char *arg)
{
    if (!arg) return;
    r->has_fade = true;
    r->fade = (uint32_t)(atof(arg) * 100);
}

static void ping_done(esp_ping_handle_t h, void *arg)
{
    uint32_t sent = 0, got = 0;
    ip_addr_t to;
    esp_ping_get_profile(h, ESP_PING_PROF_REQUEST, &sent, sizeof(sent));
    esp_ping_get_profile(h, ESP_PING_PROF_REPLY, &got, sizeof(got));
    esp_ping_get_profile(h, ESP_PING_PROF_IPADDR, &to, sizeof(to));
    printf("ping %s: %u of %u answered\n", ipaddr_ntoa(&to), (unsigned)got, (unsigned)sent);
    esp_ping_delete_session(h);
}

static esp_err_t ping(const char *ip)
{
    esp_ping_config_t c = ESP_PING_DEFAULT_CONFIG();
    if (!ipaddr_aton(ip, &c.target_addr)) return ESP_ERR_INVALID_ARG;
    c.count = 4;
    const esp_ping_callbacks_t cb = {.on_ping_end = ping_done};
    esp_ping_handle_t h;
    esp_err_t err = esp_ping_new_session(&c, &cb, &h);
    return err == ESP_OK ? esp_ping_start(h) : err;
}

static void run(char *line)
{
    char *a[7] = {0}, *save = NULL;
    int n = 0;
    for (char *t = strtok_r(line, " ", &save); t && n < 7; t = strtok_r(NULL, " ", &save)) a[n++] = t;
    if (n == 0) return;
    const char *c = a[0], *id = a[1] ? a[1] : "";
    light_view_t v;
    light_req_t r = {0};
    bool request = true;
    esp_err_t err = ESP_OK;

    if (!strcmp(c, "on") || !strcmp(c, "off")) {
        r.has_on = true;
        r.on = c[1] == 'n';
        set_fade(&r, a[2]);
    } else if (!strcmp(c, "rgb") && n >= 5) {
        r.mode = REQ_RGB;
        r.r = atoi(a[2]);
        r.g = atoi(a[3]);
        r.b = atoi(a[4]);
        set_fade(&r, a[5]);
    } else if (!strcmp(c, "white")) {
        r.mode = REQ_WHITE;
    } else if (!strcmp(c, "bri") && n >= 3) {
        r.has_brightness = true;
        r.brightness = atoi(a[2]);
        set_fade(&r, a[3]);
    } else if (!strcmp(c, "effect") && n >= 3) {
        r.mode = REQ_EFFECT;
        r.effect = atoi(a[2]);
        r.has_speed = a[3] != NULL;
        r.speed = a[3] ? atoi(a[3]) : 0;
    } else {
        request = false;
    }

    if (request) {
        err = ble_light_request(id, &r, &v);
        if (err == ESP_OK) show_light(&v);
    } else if (!strcmp(c, "scan")) {
        ble_scan(8000);
    } else if (!strcmp(c, "found")) {
        static found_view_t f[MAX_FOUND];
        int k = ble_found(f);
        for (int i = 0; i < k; i++)
            printf("%s '%s' rssi=%d product=0x%02x ble=%d fw=%02X.%02X type=%d supported=%d added=%d\n", f[i].id,
                   f[i].adv.name, f[i].rssi, f[i].adv.dev.product_id, f[i].adv.dev.ble_version, f[i].adv.dev.fw_version,
                   f[i].adv.dev.led_version, f[i].addr_type, lw_supported(&f[i].adv.dev),
                   f[i].added);
        printf("%d found, scanning=%d\n", k, ble_scanning());
    } else if (!strcmp(c, "lights")) {
        light_view_t l[MAX_LIGHTS];
        int k = ble_lights(l);
        for (int i = 0; i < k; i++) show_light(&l[i]);
        printf("%d light(s), heap %u min %u\n", k, (unsigned)esp_get_free_heap_size(),
               (unsigned)esp_get_minimum_free_heap_size());
    } else if (!strcmp(c, "blink")) {
        err = ble_identify(id);
    } else if (!strcmp(c, "add")) {
        err = ble_light_add(id, a[2], &v);
        if (err == ESP_OK) show_light(&v);
    } else if (!strcmp(c, "remove")) {
        err = ble_light_remove(id);
    } else if (!strcmp(c, "raw") && n >= 3) {
        uint8_t b[16];
        size_t len = 0;
        unsigned x;
        for (const char *h = a[2]; len < sizeof(b) && sscanf(h, "%2x", &x) == 1; h += 2) b[len++] = x;
        err = ble_raw(id, b, len);
    } else if (!strcmp(c, "mute") || !strcmp(c, "unmute")) {
        wifi_mute(c[0] == 'm');
    } else if (!strcmp(c, "drop")) {
        err = ble_drop(id);
    } else if (!strcmp(c, "trace")) {
        ble_trace(id[0] == '1');
    } else if (!strcmp(c, "wifi")) {
        if (n == 1) {
            wifi_status_t w;
            wifi_status(&w);
            printf("portal=%d connected=%d ip=%s rssi=%d error=%s\n", w.portal, w.connected, w.ip, w.rssi, w.last_error);
        } else if (n == 2 && !strcmp(id, "forget")) {
            wifi_forget();
        } else {
            err = wifi_try(id, a[2] ? a[2] : "");
        }
    } else if (!strcmp(c, "portal")) {
        wifi_open_portal();
    } else if (!strcmp(c, "networks")) {
        static wifi_network_t w[20];
        int k = wifi_scan(w, 20);
        for (int i = 0; i < k; i++) printf("%4d %s %s\n", w[i].rssi, w[i].secure ? "secure" : "open  ", w[i].ssid);
        if (k < 0) err = ESP_ERR_INVALID_STATE;
    } else if (!strcmp(c, "ping")) {
        err = ping(id);
#ifdef USB_TUNNEL
    } else if (!strcmp(c, "tunnel")) {
        usb_tunnel_run();
#endif
    } else if (!strcmp(c, "restart")) {
        esp_restart();
    } else {
        printf("%s", HELP);
    }
    printf("%s\n", err == ESP_OK ? "OK" : esp_err_to_name(err));
}

#ifdef USB_TUNNEL
#define RX_BUF 12288
#else
#define RX_BUF 256
#endif

static void task(void *arg)
{
    char line[128];
    size_t len = 0;
    for (;;) {
        uint8_t ch;
        if (uart_read_bytes(UART_NUM_0, &ch, 1, portMAX_DELAY) != 1) continue;
        if (ch == '\r' || ch == '\n') {
            line[len] = '\0';
            if (len) run(line);
            len = 0;
        } else if (len < sizeof(line) - 1) {
            line[len++] = ch;
        }
    }
}

void console_start(void)
{
    uart_driver_install(UART_NUM_0, RX_BUF, 0, 0, NULL, 0);
    uart_vfs_dev_use_driver(UART_NUM_0);
    xTaskCreate(task, "console", 4096, NULL, 2, NULL);
}

#include "wifi_manager.h"

#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "light_core.h" /* time_reached, backoff_ms */
#include "lwip/sockets.h"
#include "net_util.h"
#include "nvs.h"
#include "ping/ping_sock.h"

static const char *TAG = "wifi";

#define NS "wifi"
#define TRIAL_TIMEOUT_MS 25000
#define PORTAL_LINGER_MS 60000
#define PORTAL_MANUAL_MS 600000
#define PORTAL_AFTER_LOSS_MS 180000
#define ALIVE_INTERVAL_MS 20000
#define ALIVE_MAX_MISSED 4
#define ROAM_FIRST_MS 30000
#define ROAM_INTERVAL_MS 600000
#define ROAM_BELOW_DBM -65 /* good enough above this */
#define ROAM_GAIN_DB 10

typedef struct {
    char ssid[33];
    char password[65];
} creds_t;

typedef enum { M_DISCONNECTED, M_GOT_IP, M_TRY, M_FORGET, M_PORTAL } msg_type_t;
typedef struct {
    uint8_t type, reason;
    creds_t creds;
} msg_t;

static QueueHandle_t s_queue;
static SemaphoreHandle_t s_lock; /* guards the state below against readers */
static wifi_listener_t s_listener;
static esp_netif_t *s_sta, *s_ap;
static char s_ap_ssid[33];

static creds_t s_saved, s_active;
static bool s_have_saved, s_trial, s_connected, s_portal, s_connecting, s_leaving;
static const char *s_error = "";
static uint32_t s_attempts, s_retry_at, s_trial_end, s_lost_at, s_portal_close_at, s_leave_until;
static bool s_portal_closing;

/* Is the link alive? Set by the ping task, read by the manager. */
static volatile bool s_ping_busy, s_ping_answered;
static bool s_gateway_answers, s_mute;
static int s_missed;
static uint32_t s_alive_at, s_roam_at;
static uint8_t s_prefer[6]; /* access point for the next attempt only */
static bool s_have_prefer;

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

/* ------------------------------------------------------------------ credentials */

static void creds_load(void)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    size_t a = sizeof(s_saved.ssid), b = sizeof(s_saved.password);
    s_have_saved = nvs_get_str(h, "ssid", s_saved.ssid, &a) == ESP_OK &&
                   nvs_get_str(h, "pass", s_saved.password, &b) == ESP_OK && s_saved.ssid[0];
    nvs_close(h);
}

static void creds_store(const creds_t *c)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        if (c) {
            err = nvs_set_str(h, "ssid", c->ssid);
            if (err == ESP_OK) err = nvs_set_str(h, "pass", c->password);
        } else {
            err = nvs_erase_all(h);
        }
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err != ESP_OK) ESP_LOGE(TAG, "storing credentials failed: %s", esp_err_to_name(err));
}

/* ------------------------------------------------------------------ captive portal DNS */

static void dns_task(void *arg)
{
    const uint8_t ip[4] = {192, 168, 4, 1};
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(53)};
    memcpy(&addr.sin_addr.s_addr, ip, 4); /* only on the access point's address */
    int sock = -1;
    uint8_t in[256], out[288];
    for (;;) {
        if (!s_portal) {
            if (sock >= 0) close(sock);
            sock = -1;
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        if (sock < 0) {
            sock = socket(AF_INET, SOCK_DGRAM, 0);
            struct timeval tv = {.tv_sec = 1};
            setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            if (sock < 0 || bind(sock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
                if (sock >= 0) close(sock);
                sock = -1;
                vTaskDelay(pdMS_TO_TICKS(1000));
                continue;
            }
        }
        struct sockaddr_in from;
        socklen_t flen = sizeof(from);
        int n = recvfrom(sock, in, sizeof(in), 0, (struct sockaddr *)&from, &flen);
        if (n <= 0) continue;
        size_t len = dns_reply(in, n, ip, out, sizeof(out));
        if (len) sendto(sock, out, len, 0, (struct sockaddr *)&from, flen);
    }
}

/* ------------------------------------------------------------------ manager task */

static void portal_set(bool on)
{
    if (on == s_portal) return;
    ESP_LOGI(TAG, "setup portal %s", on ? "on" : "off");
    if (on) {
        wifi_config_t c = {.ap = {.channel = 1, .max_connection = 4, .authmode = WIFI_AUTH_OPEN}};
        strlcpy((char *)c.ap.ssid, s_ap_ssid, sizeof(c.ap.ssid));
        c.ap.ssid_len = strlen(s_ap_ssid);
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_mode(WIFI_MODE_APSTA)); /* station stays, for scanning */
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_config(WIFI_IF_AP, &c));
    } else {
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_mode(WIFI_MODE_STA));
    }
    s_portal = on;
    s_portal_closing = false;
}

static void connect_active(void)
{
    wifi_config_t c = {0};
    memcpy(c.sta.ssid, s_active.ssid, strlen(s_active.ssid));
    memcpy(c.sta.password, s_active.password, strlen(s_active.password));
    c.sta.scan_method = WIFI_ALL_CHANNEL_SCAN; /* on a mesh, take the strongest access point */
    c.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    /* After a sudden reset the access point refuses us until it has given up on the old session. Without retries
     * the next one is taken, however weak. */
    c.sta.failure_retry_cnt = 3;
    if (s_have_prefer) {
        memcpy(c.sta.bssid, s_prefer, sizeof(s_prefer));
        c.sta.bssid_set = true;
        s_have_prefer = false;
    }
    c.sta.threshold.authmode = s_active.password[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    c.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    c.sta.pmf_cfg.capable = true;
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &c);
    if (err == ESP_OK) err = esp_wifi_connect();
    s_connecting = err == ESP_OK;
    s_attempts++;
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "connect: %s", esp_err_to_name(err));
        s_retry_at = now_ms() + 2000;
    }
}

/* Drops the current association first, if any; the connection starts from the task loop. */
static void switch_to(const creds_t *c)
{
    s_active = *c;
    s_attempts = 0;
    s_retry_at = now_ms();
    if (s_connected || s_connecting) {
        s_leaving = true;
        s_leave_until = now_ms() + 1500;
        esp_wifi_disconnect();
    }
    s_connected = s_connecting = false;
}

static const char *classify(uint8_t reason)
{
    switch (reason) {
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE:
    case WIFI_REASON_802_1X_AUTH_FAILED: return "auth";
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD: return "not_found";
    default: return "timeout";
    }
}

static void trial_failed(const char *why)
{
    ESP_LOGW(TAG, "network rejected: %s", why);
    s_trial = false;
    s_error = why;
    if (s_have_saved) {
        switch_to(&s_saved);
        s_lost_at = now_ms();
    } else {
        esp_wifi_disconnect();
        s_connecting = false;
    }
}

static void handle(const msg_t *m)
{
    uint32_t now = now_ms();
    switch (m->type) {
    case M_GOT_IP:
        if (s_leaving) break;
        ESP_LOGI(TAG, "connected");
        s_connected = true;
        s_connecting = false;
        s_attempts = 0;
        s_error = "";
        s_gateway_answers = false;
        s_missed = 0;
        s_alive_at = now + 2000;
        s_roam_at = now + ROAM_FIRST_MS;
        if (s_trial) {
            s_trial = false;
            s_saved = s_active;
            s_have_saved = true;
            creds_store(&s_saved);
        }
        if (s_portal) { /* leave time for the setup page to show the new address */
            s_portal_closing = true;
            s_portal_close_at = now + PORTAL_LINGER_MS;
        }
        break;
    case M_DISCONNECTED:
        if (s_leaving) {
            s_leaving = false;
            break;
        }
        ESP_LOGW(TAG, "disconnected, reason %d", m->reason);
        if (s_connected) s_lost_at = now;
        s_connected = s_connecting = false;
        s_portal_closing = false;
        if (s_trial) {
            const char *why = classify(m->reason);
            if (s_attempts >= 3) {
                trial_failed(why);
                break;
            }
            s_error = "";
            s_retry_at = now + 500;
        } else {
            uint32_t wait = backoff_ms(s_attempts ? s_attempts : 1);
            /* Every attempt drags the access point off its channel, so go easy while someone may be using it. */
            s_retry_at = now + (s_portal && wait < 30000 ? 30000 : wait);
        }
        break;
    case M_TRY:
        s_trial = true;
        s_have_prefer = false;
        s_error = "";
        s_trial_end = now + TRIAL_TIMEOUT_MS;
        s_portal_closing = false;
        switch_to(&m->creds);
        break;
    case M_FORGET:
        creds_store(NULL);
        s_have_saved = s_trial = false;
        s_error = "";
        memset(&s_saved, 0, sizeof(s_saved));
        if (s_connected || s_connecting) {
            s_leaving = true;
            s_leave_until = now + 1500;
            esp_wifi_disconnect();
        }
        s_connected = s_connecting = false;
        portal_set(true);
        break;
    case M_PORTAL:
        portal_set(true);
        s_portal_closing = s_connected;
        s_portal_close_at = now + PORTAL_MANUAL_MS;
        break;
    }
}

/* ---- link supervision ---- */

static void ping_end(esp_ping_handle_t h, void *arg)
{
    uint32_t got = 0;
    esp_ping_get_profile(h, ESP_PING_PROF_REPLY, &got, sizeof(got));
    esp_ping_delete_session(h);
    s_ping_answered = got > 0;
    s_ping_busy = false;
}

static bool ping_gateway(void)
{
    esp_netif_ip_info_t ip;
    if (esp_netif_get_ip_info(s_sta, &ip) != ESP_OK || ip.gw.addr == 0) return false;
    esp_ping_config_t c = ESP_PING_DEFAULT_CONFIG();
    c.count = 1;
    c.timeout_ms = 3000;
    c.target_addr.type = IPADDR_TYPE_V4;
    c.target_addr.u_addr.ip4.addr = s_mute ? esp_ip4addr_aton("192.0.2.1") : ip.gw.addr;
    const esp_ping_callbacks_t cb = {.on_ping_end = ping_end};
    esp_ping_handle_t h;
    if (esp_ping_new_session(&c, &cb, &h) != ESP_OK) return false;
    s_ping_busy = true;
    s_ping_answered = false;
    if (esp_ping_start(h) == ESP_OK) return true;
    s_ping_busy = false;
    esp_ping_delete_session(h);
    return false;
}

/* The driver can believe in a link that carries nothing any more, for example after the access point restarted. */
static void check_alive(uint32_t now)
{
    static bool waiting;
    if (waiting && !s_ping_busy) {
        waiting = false;
        if (s_ping_answered) {
            s_gateway_answers = true;
            s_missed = 0;
        } else if (s_connected && s_gateway_answers) { /* some routers never answer: then we cannot tell */
            s_missed++;
            ESP_LOGW(TAG, "router did not answer (%d)", s_missed);
        }
    }
    if (!s_connected) return;
    if (s_missed >= ALIVE_MAX_MISSED) {
        ESP_LOGW(TAG, "link is dead, reconnecting");
        s_missed = 0;
        s_lost_at = now;
        creds_t c = s_active;
        switch_to(&c);
        return;
    }
    if (!waiting && time_reached(now, s_alive_at)) {
        s_alive_at = now + (s_missed ? 5000 : ALIVE_INTERVAL_MS);
        waiting = ping_gateway();
    }
}

static bool roam_due(uint32_t now, wifi_ap_record_t *cur)
{
    if (!s_connected || s_trial || s_portal || !time_reached(now, s_roam_at)) return false;
    s_roam_at = now + ROAM_INTERVAL_MS;
    return esp_wifi_sta_get_ap_info(cur) == ESP_OK && cur->rssi < ROAM_BELOW_DBM;
}

/* Takes about two seconds, so it runs without the lock. */
static bool find_better(const wifi_ap_record_t *cur, wifi_ap_record_t *best)
{
    wifi_scan_config_t c = {.ssid = (uint8_t *)cur->ssid};
    if (esp_wifi_scan_start(&c, true) != ESP_OK) return false;
    best->rssi = cur->rssi + ROAM_GAIN_DB - 1;
    bool found = false;
    wifi_ap_record_t r;
    while (esp_wifi_scan_get_ap_record(&r) == ESP_OK) {
        if (r.rssi <= best->rssi || memcmp(r.bssid, cur->bssid, sizeof(r.bssid)) == 0) continue;
        *best = r;
        found = true;
    }
    esp_wifi_clear_ap_list();
    return found;
}

static void tick(void)
{
    uint32_t now = now_ms();
    if (s_leaving) {
        if (!time_reached(now, s_leave_until)) return;
        s_leaving = false;
    }
    if (s_trial && time_reached(now, s_trial_end)) trial_failed("timeout");
    bool want = s_trial || s_have_saved;
    if (want && !s_connected && !s_connecting && time_reached(now, s_retry_at)) connect_active();
    if (s_have_saved && !s_connected && !s_portal && time_reached(now, s_lost_at + PORTAL_AFTER_LOSS_MS))
        portal_set(true);
    if (s_portal && s_portal_closing && time_reached(now, s_portal_close_at)) portal_set(false);
    check_alive(now);
}

static void manager_task(void *arg)
{
    for (;;) {
        msg_t m;
        bool got = xQueueReceive(s_queue, &m, pdMS_TO_TICKS(250)) == pdTRUE;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        bool portal = s_portal;
        if (got) handle(&m);
        tick();
        bool changed = got || portal != s_portal;
        wifi_ap_record_t cur, best;
        bool roam = roam_due(now_ms(), &cur);
        xSemaphoreGive(s_lock);
        if (roam && find_better(&cur, &best)) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            if (s_connected && !s_trial) {
                ESP_LOGI(TAG, "moving to a stronger access point: %d -> %d dBm", cur.rssi, best.rssi);
                memcpy(s_prefer, best.bssid, sizeof(s_prefer));
                s_have_prefer = true;
                creds_t c = s_active;
                switch_to(&c);
                s_lost_at = now_ms();
            }
            xSemaphoreGive(s_lock);
        }
        if (changed && s_listener) s_listener();
    }
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    msg_t m = {0};
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        m.type = M_DISCONNECTED;
        m.reason = ((wifi_event_sta_disconnected_t *)data)->reason;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        m.type = M_GOT_IP;
    } else {
        return;
    }
    xQueueSend(s_queue, &m, portMAX_DELAY);
}

/* ------------------------------------------------------------------ public */

esp_err_t wifi_start(const char *hostname, const char *ap_ssid, wifi_listener_t listener)
{
    s_listener = listener;
    strlcpy(s_ap_ssid, ap_ssid, sizeof(s_ap_ssid));
    s_queue = xQueueCreate(8, sizeof(msg_t));
    s_lock = xSemaphoreCreateMutex();
    if (!s_queue || !s_lock) return ESP_ERR_NO_MEM;

    s_sta = esp_netif_create_default_wifi_sta();
    s_ap = esp_netif_create_default_wifi_ap();
    esp_netif_set_hostname(s_sta, hostname);

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&init);
    if (err != ESP_OK) return err;
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM)); /* credentials live in our own namespace */
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_MIN_MODEM)); /* required while Bluetooth shares the radio */
    ESP_ERROR_CHECK(esp_wifi_start());

    creds_load();
    s_active = s_saved;
    s_lost_at = s_retry_at = now_ms();
    if (!s_have_saved) portal_set(true);
    if (xTaskCreate(manager_task, "wifi_mgr", 4096, NULL, 5, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    if (xTaskCreate(dns_task, "dns", 3072, NULL, 3, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    return ESP_OK;
}

void wifi_status(wifi_status_t *o)
{
    memset(o, 0, sizeof(*o));
    xSemaphoreTake(s_lock, portMAX_DELAY);
    o->portal = s_portal;
    o->station = s_have_saved || s_trial;
    o->connected = s_connected;
    o->last_error = s_error;
    xSemaphoreGive(s_lock);
    if (!o->connected) return;
    strlcpy(o->ssid, s_active.ssid, sizeof(o->ssid));
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) o->rssi = ap.rssi;
    esp_netif_ip_info_t ip;
    if (esp_netif_get_ip_info(s_sta, &ip) == ESP_OK) esp_ip4addr_ntoa(&ip.ip, o->ip, sizeof(o->ip));
}

void wifi_mute(bool on) { s_mute = on; }

bool wifi_provisioned(void) { return s_have_saved; }

esp_err_t wifi_try(const char *ssid, const char *password)
{
    size_t s = strlen(ssid), p = strlen(password);
    if (s < 1 || s > 32 || (p > 0 && p < 8) || p > 64) return ESP_ERR_INVALID_ARG;
    msg_t m = {.type = M_TRY};
    strlcpy(m.creds.ssid, ssid, sizeof(m.creds.ssid));
    strlcpy(m.creds.password, password, sizeof(m.creds.password));
    /* Visible at once, so a client polling right after the request does not see a stale result. */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_error = "";
    s_connected = false;
    s_connecting = true;
    xSemaphoreGive(s_lock);
    return xQueueSend(s_queue, &m, pdMS_TO_TICKS(1000)) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

void wifi_forget(void)
{
    msg_t m = {.type = M_FORGET};
    xQueueSend(s_queue, &m, pdMS_TO_TICKS(1000));
}

void wifi_open_portal(void)
{
    msg_t m = {.type = M_PORTAL};
    xQueueSend(s_queue, &m, pdMS_TO_TICKS(1000));
}

int wifi_scan(wifi_network_t *out, int max)
{
    wifi_scan_config_t c = {.scan_time.active = {.min = 60, .max = 150}};
    if (esp_wifi_scan_start(&c, true) != ESP_OK) return -1;
    int n = 0;
    wifi_ap_record_t r;
    while (esp_wifi_scan_get_ap_record(&r) == ESP_OK) { /* strongest first */
        bool dup = r.ssid[0] == '\0';
        for (int i = 0; i < n && !dup; i++) dup = strcmp(out[i].ssid, (char *)r.ssid) == 0;
        if (dup || n == max) continue;
        strlcpy(out[n].ssid, (char *)r.ssid, sizeof(out[n].ssid));
        out[n].rssi = r.rssi;
        out[n++].secure = r.authmode != WIFI_AUTH_OPEN;
    }
    esp_wifi_clear_ap_list();
    return n;
}

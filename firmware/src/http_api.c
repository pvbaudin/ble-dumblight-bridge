#include "http_api.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "api_codec.h"
#include "device.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "hue.h"
#include "hue_ssdp.h"
#include "lwip/sockets.h"
#include "mdns_service.h"
#include "net_util.h"
#include "wifi_manager.h"

static const char *TAG = "http";

#define MAX_BODY 1024
#define MAX_SOCKETS 12
#define MAX_NETWORKS 24

extern const uint8_t ui_start[] asm("_binary_index_html_gz_start");
extern const uint8_t ui_end[] asm("_binary_index_html_gz_end");

static httpd_handle_t s_server;

/* ------------------------------------------------------------------ responses */

static const char *status_line(int code)
{
    switch (code) {
    case 200: return "200 OK";
    case 201: return "201 Created";
    case 202: return "202 Accepted";
    case 204: return "204 No Content";
    case 400: return "400 Bad Request";
    case 403: return "403 Forbidden";
    case 404: return "404 Not Found";
    case 409: return "409 Conflict";
    case 413: return "413 Content Too Large";
    case 415: return "415 Unsupported Media Type";
    case 422: return "422 Unprocessable Content";
    case 503: return "503 Service Unavailable";
    default: return "500 Internal Server Error";
    }
}

/* Takes ownership of `body`. Handlers may answer before reading the whole request: the server discards the rest. */
static esp_err_t reply(httpd_req_t *req, int code, cJSON *body)
{
    char *text = body ? cJSON_PrintUnformatted(body) : NULL;
    bool oom = body && !text;
    cJSON_Delete(body);
    httpd_resp_set_status(req, status_line(oom ? 500 : code));
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_send(req, text, text ? HTTPD_RESP_USE_STRLEN : 0);
    free(text);
    return err;
}

static esp_err_t fail(httpd_req_t *req, int code, const char *error, const char *message)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "error", error);
    cJSON_AddStringToObject(o, "message", message);
    return reply(req, code, o);
}

static esp_err_t ok_status(httpd_req_t *req, int code, const char *status)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "status", status);
    return reply(req, code, o);
}

static esp_err_t fail_err(httpd_req_t *req, esp_err_t err)
{
    switch (err) {
    case ESP_ERR_NOT_FOUND: return fail(req, 404, "not_found", "No such light. Scan first when adding one.");
    case ESP_ERR_NOT_SUPPORTED: return fail(req, 422, "unsupported", "This kind of light is not supported.");
    case ESP_ERR_NO_MEM: return fail(req, 409, "full", "The bridge has no free slot for another light.");
    case ESP_ERR_NOT_FINISHED: return fail(req, 409, "busy", "A test blink is in progress.");
    default: return fail(req, 500, "internal", esp_err_to_name(err));
    }
}

/* ------------------------------------------------------------------ objects */

static cJSON *wifi_json(bool with_error)
{
    wifi_status_t w;
    wifi_status(&w);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "mode", !w.portal ? "sta" : w.station ? "apsta" : "ap");
    cJSON_AddBoolToObject(o, "connected", w.connected);
    cJSON_AddStringToObject(o, "ssid", w.ssid);
    cJSON_AddStringToObject(o, "ip", w.ip);
    cJSON_AddNumberToObject(o, "rssi", w.rssi);
    if (with_error) cJSON_AddStringToObject(o, "last_error", w.last_error);
    return o;
}

static cJSON *info_json(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "id", g_device.id);
    cJSON_AddStringToObject(o, "name", g_device.name);
    cJSON_AddStringToObject(o, "version", device_version());
    cJSON_AddNumberToObject(o, "api", 1);
    cJSON_AddStringToObject(o, "hostname", g_device.hostname);
    cJSON_AddNumberToObject(o, "max_lights", MAX_LIGHTS);
    cJSON_AddBoolToObject(o, "hue_emulation", g_device.hue);
    cJSON_AddNumberToObject(o, "uptime", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddNumberToObject(o, "free_heap", esp_get_free_heap_size());
    cJSON_AddNumberToObject(o, "min_free_heap", esp_get_minimum_free_heap_size());
    cJSON_AddStringToObject(o, "reset_reason", device_reset_reason());
    cJSON_AddItemToObject(o, "wifi", wifi_json(false));
    return o;
}

static cJSON *lights_json(void)
{
    light_view_t v[MAX_LIGHTS];
    int n = ble_lights(v);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(o, "lights", api_lights(v, n));
    return o;
}

static cJSON *scan_json(void)
{
    static found_view_t v[MAX_FOUND]; /* only used from the server task */
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "scanning", ble_scanning());
    cJSON_AddItemToObject(o, "devices", api_found(v, ble_found(v)));
    return o;
}

/* ------------------------------------------------------------------ WebSocket push
 * Changes set a bit; a timer turns pending bits into one job on the server task, which is then the only
 * task that ever writes to a socket. */

enum { P_LIGHTS = 1, P_INFO = 2, P_SCAN = 4, P_IDENT = 8 };
static atomic_uint s_dirty;
static atomic_bool s_push_queued;
static char s_ident_id[ID_LEN];
static ident_status_t s_ident_status;

static void ws_broadcast(const char *type, cJSON *o)
{
    cJSON_AddStringToObject(o, "type", type);
    char *text = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!text) return;
    httpd_ws_frame_t f = {.type = HTTPD_WS_TYPE_TEXT, .payload = (uint8_t *)text, .len = strlen(text), .final = true};
    int fds[MAX_SOCKETS];
    size_t n = MAX_SOCKETS;
    if (httpd_get_client_list(s_server, &n, fds) == ESP_OK) {
        for (size_t i = 0; i < n; i++) {
            if (httpd_ws_get_fd_info(s_server, fds[i]) != HTTPD_WS_CLIENT_WEBSOCKET) continue;
            if (httpd_ws_send_frame_async(s_server, fds[i], &f) != ESP_OK)
                httpd_sess_trigger_close(s_server, fds[i]);
        }
    }
    free(text);
}

static void push_work(void *arg)
{
    atomic_store(&s_push_queued, false);
    unsigned d = atomic_exchange(&s_dirty, 0);
    if (d & P_INFO) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddItemToObject(o, "info", info_json());
        ws_broadcast("info", o);
    }
    if (d & P_LIGHTS) ws_broadcast("lights", lights_json());
    if (d & P_SCAN) ws_broadcast("scan", scan_json());
    if (d & P_IDENT) {
        static const char *const names[] = {"connecting", "blinking", "done", "failed"};
        char addr[18];
        api_format_address(s_ident_id, addr);
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "address", addr);
        cJSON_AddStringToObject(o, "status", names[s_ident_status]);
        ws_broadcast("identify", o);
    }
}

static void push_timer(void *arg)
{
    static int ticks, scan_hold;
    if (++ticks % 300 == 0) atomic_fetch_or(&s_dirty, P_INFO); /* heartbeat, every 30 s */
    unsigned d = atomic_load(&s_dirty);
    if (scan_hold > 0) scan_hold--;
    if (d == P_SCAN && scan_hold > 0 && ble_scanning()) return; /* about one update a second while scanning */
    if (d == 0 || atomic_exchange(&s_push_queued, true)) return;
    if (d & P_SCAN) scan_hold = 10;
    if (httpd_queue_work(s_server, push_work, NULL) != ESP_OK) atomic_store(&s_push_queued, false);
}

void http_push_lights(void) { atomic_fetch_or(&s_dirty, P_LIGHTS); }
void http_push_scan(void) { atomic_fetch_or(&s_dirty, P_SCAN); }
void http_push_info(void) { atomic_fetch_or(&s_dirty, P_INFO); }
void http_push_identify(const char *id, ident_status_t status)
{
    strlcpy(s_ident_id, id, sizeof(s_ident_id));
    s_ident_status = status;
    atomic_fetch_or(&s_dirty, P_IDENT);
}

/* ------------------------------------------------------------------ guards */

static bool header(httpd_req_t *req, const char *name, char *out, size_t cap)
{
    out[0] = '\0';
    return httpd_req_get_hdr_value_str(req, name, out, cap) == ESP_OK;
}

static bool host_ok(httpd_req_t *req)
{
    char host[96];
    return header(req, "Host", host, sizeof(host)) && host_is_ours(host, g_device.hostname);
}

static esp_err_t ws_before(httpd_req_t *req)
{
    char host[96], origin[128];
    header(req, "Host", host, sizeof(host));
    size_t olen = httpd_req_get_hdr_value_len(req, "Origin");
    bool ok = host_is_ours(host, g_device.hostname);
    if (ok && olen) ok = header(req, "Origin", origin, sizeof(origin)) && origin_matches(origin, host);
    if (ok) return ESP_OK;
    httpd_resp_set_hdr(req, "Connection", "close");
    fail(req, 403, "forbidden", "Cross-site WebSocket refused.");
    return ESP_FAIL;
}

static esp_err_t ws_after(httpd_req_t *req)
{
    atomic_fetch_or(&s_dirty, P_INFO | P_LIGHTS); /* snapshot for the newcomer */
    return ESP_OK;
}

static esp_err_t ws_frame(httpd_req_t *req)
{
    if (req->method == HTTP_GET) return ESP_OK;
    uint8_t buf[128];
    httpd_ws_frame_t f = {.payload = buf};
    esp_err_t err = httpd_ws_recv_frame(req, &f, 0);
    if (err != ESP_OK || f.len > sizeof(buf)) return ESP_FAIL; /* closes the socket */
    return f.len ? httpd_ws_recv_frame(req, &f, sizeof(buf)) : ESP_OK;
}

/* ------------------------------------------------------------------ firmware update */

static esp_err_t recv_exact(httpd_req_t *req, char *buf, size_t n)
{
    int idle = 0;
    while (n > 0) {
        int r = httpd_req_recv(req, buf, n);
        if (r == HTTPD_SOCK_ERR_TIMEOUT && ++idle < 6) continue;
        if (r <= 0) return ESP_FAIL;
        idle = 0;
        buf += r;
        n -= r;
    }
    return ESP_OK;
}

static esp_err_t ota(httpd_req_t *req)
{
    enum { CHUNK = 4096 };
    static bool busy;
    const size_t desc_at = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t);
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    size_t left = req->content_len;
    if (!part || left < desc_at + sizeof(esp_app_desc_t) || left > part->size)
        return fail(req, 400, "bad_request", "The file is not a firmware image that fits this device.");
    if (busy)
        return fail(req, 409, "busy", "An update is already running.");
    char *buf = malloc(CHUNK);
    if (!buf) return fail(req, 500, "internal", "Out of memory.");
    busy = true;
    esp_ota_handle_t h = 0;
    esp_err_t err = ESP_OK;
    const char *why = NULL;
    bool first = true;
    while (left > 0 && err == ESP_OK) {
        size_t n = left < CHUNK ? left : CHUNK;
        if ((err = recv_exact(req, buf, n)) != ESP_OK) {
            why = "The upload was interrupted.";
            break;
        }
        if (first) {
            esp_app_desc_t d;
            memcpy(&d, buf + desc_at, sizeof(d));
            if (d.magic_word != ESP_APP_DESC_MAGIC_WORD ||
                strncmp(d.project_name, esp_app_get_description()->project_name, sizeof(d.project_name)) != 0) {
                err = ESP_ERR_INVALID_ARG;
                why = "This is not BLE Dumblight Bridge firmware.";
                break;
            }
            err = esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &h);
            first = false;
        }
        if (err == ESP_OK) err = esp_ota_write(h, buf, n);
        left -= n;
    }
    free(buf);
    if (err == ESP_OK) {
        err = esp_ota_end(h); /* verifies the checksum */
        h = 0;
        if (err == ESP_OK) err = esp_ota_set_boot_partition(part);
    }
    if (h) esp_ota_abort(h);
    busy = false;
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "update failed: %s", esp_err_to_name(err));
        return fail(req, 400, "bad_request", why ? why : "The firmware image is damaged.");
    }
    ok_status(req, 200, "rebooting");
    device_restart_soon();
    return ESP_OK;
}

/* ------------------------------------------------------------------ routes */

static esp_err_t get_networks(httpd_req_t *req)
{
    wifi_network_t *n = calloc(MAX_NETWORKS, sizeof(*n));
    int count = n ? wifi_scan(n, MAX_NETWORKS) : -1;
    if (count < 0) {
        free(n);
        return fail(req, 409, "busy", "The radio is busy connecting. Try again in a few seconds.");
    }
    cJSON *o = cJSON_CreateObject(), *a = cJSON_AddArrayToObject(o, "networks");
    for (int i = 0; i < count; i++) {
        cJSON *e = cJSON_CreateObject();
        cJSON_AddStringToObject(e, "ssid", n[i].ssid);
        cJSON_AddNumberToObject(e, "rssi", n[i].rssi);
        cJSON_AddBoolToObject(e, "secure", n[i].secure);
        cJSON_AddItemToArray(a, e);
    }
    free(n);
    return reply(req, 200, o);
}

static esp_err_t post_wifi(httpd_req_t *req, const cJSON *body)
{
    const cJSON *s = cJSON_GetObjectItemCaseSensitive(body, "ssid");
    const cJSON *p = cJSON_GetObjectItemCaseSensitive(body, "password");
    if (!cJSON_IsString(s) || (p && !cJSON_IsString(p)))
        return fail(req, 400, "bad_request", "ssid and password must be strings");
    if (wifi_try(s->valuestring, p ? p->valuestring : "") != ESP_OK)
        return fail(req, 400, "bad_request", "The network name is 1-32 bytes and the password 8-63 characters.");
    return ok_status(req, 202, "connecting");
}

static esp_err_t post_light(httpd_req_t *req, const cJSON *body)
{
    char id[ID_LEN], name[NAME_LEN] = "";
    const cJSON *a = cJSON_GetObjectItemCaseSensitive(body, "address");
    if (!cJSON_IsString(a) || !api_parse_address(a->valuestring, id))
        return fail(req, 400, "bad_request", "address must look like AA:BB:CC:DD:EE:FF");
    if (cJSON_GetObjectItemCaseSensitive(body, "name")) {
        const char *e = api_parse_name(body, "name", name);
        if (e) return fail(req, 400, "bad_request", e);
    }
    light_view_t v;
    esp_err_t err = ble_light_add(id, name, &v);
    if (err == ESP_ERR_INVALID_STATE) return fail(req, 409, "exists", "This light has already been added.");
    return err == ESP_OK ? reply(req, 201, api_light(&v)) : fail_err(req, err);
}

static esp_err_t post_state(httpd_req_t *req, const char *id, const cJSON *body)
{
    light_req_t r;
    light_view_t v;
    const char *e = api_parse_state(body, &r);
    if (e) return fail(req, 400, "bad_request", e);
    esp_err_t err = ble_light_request(id, &r, &v);
    if (err == ESP_ERR_INVALID_STATE)
        return fail(req, 503, "offline", "The light is not connected to the bridge right now.");
    if (err == ESP_ERR_INVALID_ARG) return fail(req, 400, "bad_request", light_req_check(&r, &v.dev));
    return err == ESP_OK ? reply(req, 202, api_light(&v)) : fail_err(req, err);
}

static esp_err_t route(httpd_req_t *req, const char *path, const cJSON *body)
{
    const int m = req->method;
    light_view_t v;
#define IS(method, p) (m == (method) && strcmp(path, (p)) == 0)

    if (IS(HTTP_GET, "/info")) return reply(req, 200, info_json());
    if (IS(HTTP_PATCH, "/info")) {
        char name[NAME_LEN];
        const cJSON *hue = cJSON_GetObjectItemCaseSensitive(body, "hue_emulation");
        const bool has_name = cJSON_HasObjectItem(body, "name");
        if (hue && !cJSON_IsBool(hue)) return fail(req, 400, "bad_request", "hue_emulation must be true or false");
        if (has_name || !hue) {
            const char *e = api_parse_name(body, "name", name);
            if (e) return fail(req, 400, "bad_request", e);
        }
        if (has_name) {
            device_set_name(name);
            mdns_service_update();
        }
        if (hue) {
            device_set_hue(cJSON_IsTrue(hue));
            if (hue_ssdp_update() != ESP_OK) {
                device_set_hue(false);
                return fail(req, 500, "internal", "Out of memory.");
            }
        }
        http_push_info();
        return reply(req, 200, info_json());
    }
    if (IS(HTTP_GET, "/effects")) {
        /* What every light had before there were other models; kept for older clients. */
        const lw_dev_t classic = {.product_id = 0x27, .ble_version = 5};
        return reply(req, 200, api_effects(&classic));
    }
    if (IS(HTTP_GET, "/lights")) return reply(req, 200, lights_json());
    if (IS(HTTP_POST, "/lights")) return post_light(req, body);
    if (IS(HTTP_GET, "/scan")) return reply(req, 200, scan_json());
    if (IS(HTTP_POST, "/scan")) {
        const cJSON *d = cJSON_GetObjectItemCaseSensitive(body, "duration");
        if (d && !(cJSON_IsNumber(d) && d->valuedouble >= 3 && d->valuedouble <= 30))
            return fail(req, 400, "bad_request", "duration must be 3-30 seconds");
        ble_scan(d ? (uint32_t)(d->valuedouble * 1000) : 10000);
        cJSON *o = cJSON_CreateObject();
        cJSON_AddBoolToObject(o, "scanning", true);
        return reply(req, 202, o);
    }
    if (IS(HTTP_POST, "/identify")) {
        char id[ID_LEN];
        const cJSON *a = cJSON_GetObjectItemCaseSensitive(body, "address");
        if (!cJSON_IsString(a) || !api_parse_address(a->valuestring, id))
            return fail(req, 400, "bad_request", "address must look like AA:BB:CC:DD:EE:FF");
        esp_err_t err = ble_identify(id);
        return err == ESP_OK ? ok_status(req, 202, "started") : fail_err(req, err);
    }
    if (IS(HTTP_GET, "/wifi")) return reply(req, 200, wifi_json(true));
    if (IS(HTTP_GET, "/wifi/scan")) return get_networks(req);
    if (IS(HTTP_POST, "/wifi")) return post_wifi(req, body);
    if (IS(HTTP_DELETE, "/wifi")) {
        esp_err_t err = ok_status(req, 202, "forgotten");
        wifi_forget();
        return err;
    }
    if (IS(HTTP_POST, "/reboot")) {
        device_restart_soon();
        return ok_status(req, 202, "rebooting");
    }
    if (IS(HTTP_POST, "/factory_reset")) {
        if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(body, "confirm")))
            return fail(req, 400, "bad_request", "confirm must be true");
        esp_err_t err = ok_status(req, 202, "rebooting");
        device_factory_reset();
        return err;
    }

    if (strncmp(path, "/lights/", 8) == 0) {
        char id[ID_LEN];
        const char *rest = path + 8;
        size_t n = strcspn(rest, "/");
        if (n == ID_LEN - 1) {
            memcpy(id, rest, n);
            id[n] = '\0';
            rest += n;
            if (*rest == '\0') {
                if (m == HTTP_GET) return ble_light(id, &v) ? reply(req, 200, api_light(&v))
                                                            : fail_err(req, ESP_ERR_NOT_FOUND);
                if (m == HTTP_PATCH) {
                    char name[NAME_LEN];
                    const char *e = api_parse_name(body, "name", name);
                    if (e) return fail(req, 400, "bad_request", e);
                    esp_err_t err = ble_light_rename(id, name, &v);
                    return err == ESP_OK ? reply(req, 200, api_light(&v)) : fail_err(req, err);
                }
                if (m == HTTP_DELETE) {
                    esp_err_t err = ble_light_remove(id);
                    return err == ESP_OK ? reply(req, 204, NULL) : fail_err(req, err);
                }
            }
            if (m == HTTP_GET && strcmp(rest, "/effects") == 0)
                return ble_light(id, &v) ? reply(req, 200, api_effects(&v.dev)) : fail_err(req, ESP_ERR_NOT_FOUND);
            if (m == HTTP_POST && strcmp(rest, "/state") == 0) return post_state(req, id, body);
        }
    }
#undef IS
    return fail(req, 404, "not_found", "No such endpoint.");
}

/* Reads and parses a request body. On failure the answer has been sent, or the connection is to be closed. */
static bool read_body(httpd_req_t *req, cJSON **body, esp_err_t *result)
{
    *body = NULL;
    *result = ESP_OK;
    if (req->content_len > MAX_BODY) {
        *result = fail(req, 413, "bad_request", "The request is too large.");
        return false;
    }
    char buf[MAX_BODY + 1];
    if (recv_exact(req, buf, req->content_len) != ESP_OK) {
        *result = ESP_FAIL;
        return false;
    }
    buf[req->content_len] = '\0';
    if (req->content_len && !(*body = cJSON_Parse(buf))) {
        *result = fail(req, 400, "bad_request", "Malformed JSON.");
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------ Hue emulation */

static hue_memo_t s_memo[MAX_LIGHTS]; /* only used from the server task */

static cJSON *hue_set(uint32_t number, const light_view_t *v, const cJSON *body)
{
    char address[40];
    snprintf(address, sizeof(address), "/lights/%u/state", (unsigned)number);
    light_req_t r;
    const char *e = hue_parse_state(body, &v->dev, &r);
    if (e) return hue_error(7, address, e);
    if (light_req_empty(&r)) return hue_error(6, address, "parameter not available");
    light_view_t after;
    esp_err_t err = ble_light_request(v->id, &r, &after);
    if (err != ESP_OK) return hue_error(201, address, "the light is not reachable");
    hue_remember(s_memo, number, body, &r);
    return hue_success(number, body);
}

/* An Echo sends its commands without a JSON content type, so that is not asked for here. They are PUTs, which a web
 * page elsewhere cannot send without a CORS preflight; the one POST changes nothing. */
static esp_err_t hue_api(httpd_req_t *req, hue_route_t what, uint32_t number)
{
    light_view_t v[MAX_LIGHTS];
    int n = ble_lights(v);
    const light_view_t *one = hue_find(v, n, number);
    if ((what == HUE_LIGHT || what == HUE_SET) && !one)
        return reply(req, 200, hue_error(3, "/lights", "resource not available"));
    if (what == HUE_SET) {
        cJSON *body;
        esp_err_t err;
        if (!read_body(req, &body, &err)) return err;
        cJSON *answer = hue_set(number, one, body);
        cJSON_Delete(body);
        return reply(req, 200, answer);
    }
    wifi_status_t w;
    wifi_status(&w);
    switch (what) {
    case HUE_PAIR: return reply(req, 200, hue_paired());
    case HUE_LIGHTS: return reply(req, 200, hue_lights(v, n, s_memo));
    case HUE_LIGHT: return reply(req, 200, hue_light(one, s_memo));
    case HUE_CONFIG: return reply(req, 200, hue_config(g_device.id, w.ip));
    case HUE_GROUPS: return reply(req, 200, cJSON_CreateObject());
    case HUE_ALL: {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddItemToObject(o, "lights", hue_lights(v, n, s_memo));
        cJSON_AddItemToObject(o, "config", hue_config(g_device.id, w.ip));
        return reply(req, 200, o);
    }
    default: return reply(req, 200, hue_error(1, "/", "unauthorized user"));
    }
}

static esp_err_t hue_xml(httpd_req_t *req)
{
    char xml[1200];
    wifi_status_t w;
    wifi_status(&w);
    size_t n = hue_description(g_device.id, w.ip, xml, sizeof(xml));
    httpd_resp_set_type(req, "text/xml");
    return httpd_resp_send(req, xml, n);
}

static esp_err_t api(httpd_req_t *req)
{
    char path[64];
    size_t n = strcspn(req->uri + 4, "?"); /* skip "/api" */
    if (n >= sizeof(path)) return fail(req, 404, "not_found", "No such endpoint.");
    memcpy(path, req->uri + 4, n);
    path[n] = '\0';

    if (!host_ok(req))
        return fail(req, 403, "forbidden", "Unknown Host header.");
    if (g_device.hue) {
        uint32_t number;
        const hue_method_t m = req->method == HTTP_GET    ? HUE_M_GET
                               : req->method == HTTP_POST ? HUE_M_POST
                               : req->method == HTTP_PUT  ? HUE_M_PUT
                                                          : HUE_M_OTHER;
        const hue_route_t what = hue_route(m, path, &number);
        if (what != HUE_NONE) return hue_api(req, what, number);
    }
    if (req->method == HTTP_GET) return route(req, path, NULL);

    char type[64];
    header(req, "Content-Type", type, sizeof(type));
    bool is_ota = req->method == HTTP_POST && strcmp(path, "/ota") == 0;
    const char *want = is_ota ? "application/octet-stream" : "application/json";
    if (strncasecmp(type, want, strlen(want)) != 0)
        return fail(req, 415, "content_type", is_ota ? "Send application/octet-stream." : "Send application/json.");
    if (is_ota) return ota(req);

    cJSON *body;
    esp_err_t err;
    if (!read_body(req, &body, &err)) return err;
    err = route(req, path, body);
    cJSON_Delete(body);
    return err;
}

static esp_err_t page(httpd_req_t *req)
{
    wifi_status_t w;
    if (!host_ok(req)) {
        wifi_status(&w);
        if (w.portal) { /* a phone probing for internet access: send it to the setup page */
            httpd_resp_set_status(req, "302 Found");
            httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
            httpd_resp_set_hdr(req, "Cache-Control", "no-store");
            return httpd_resp_sendstr(req, "BLE Dumblight Bridge setup");
        }
    }
    size_t n = strcspn(req->uri, "?");
    if (g_device.hue && host_ok(req) && n == 16 && strncmp(req->uri, "/description.xml", 16) == 0) return hue_xml(req);
    if (n != 1 && !(n == 11 && strncmp(req->uri, "/index.html", 11) == 0))
        return fail(req, 404, "not_found", "No such page.");
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(req, "Content-Security-Policy",
                       "default-src 'self'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
                       "img-src 'self' data:; connect-src 'self' ws:; frame-ancestors 'none'");
    return httpd_resp_send(req, (const char *)ui_start, ui_end - ui_start);
}

/* Replies go out as separate small writes; without this each one waits for the client's delayed ACK. */
static esp_err_t on_open(httpd_handle_t server, int fd)
{
    int yes = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes));
    return ESP_OK;
}

esp_err_t http_api_start(void)
{
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();
    c.stack_size = 8192;
    c.max_open_sockets = MAX_SOCKETS;
    c.max_uri_handlers = 10;
    c.lru_purge_enable = true;
    c.open_fn = on_open;
    c.uri_match_fn = httpd_uri_match_wildcard;
    c.recv_wait_timeout = 5;
    c.send_wait_timeout = 3;
    esp_err_t err = httpd_start(&s_server, &c);
    if (err != ESP_OK) return err;

    const httpd_uri_t ws = {.uri = "/api/ws",
                            .method = HTTP_GET,
                            .handler = ws_frame,
                            .is_websocket = true,
                            .ws_pre_handshake_cb = ws_before,
                            .ws_post_handshake_cb = ws_after};
    ESP_ERROR_CHECK(httpd_register_uri_handler(s_server, &ws));
    static const httpd_method_t methods[] = {HTTP_GET, HTTP_POST, HTTP_PATCH, HTTP_DELETE, HTTP_PUT};
    for (int i = 0; i < 5; i++) {
        const httpd_uri_t u = {.uri = "/api/*", .method = methods[i], .handler = api};
        ESP_ERROR_CHECK(httpd_register_uri_handler(s_server, &u));
    }
    for (int i = 0; i < 2; i++) { /* where Hue clients ask for a user name */
        const httpd_uri_t u = {.uri = "/api", .method = methods[i], .handler = api};
        ESP_ERROR_CHECK(httpd_register_uri_handler(s_server, &u));
    }
    const httpd_uri_t root = {.uri = "/*", .method = HTTP_GET, .handler = page};
    ESP_ERROR_CHECK(httpd_register_uri_handler(s_server, &root));

    const esp_timer_create_args_t t = {.callback = push_timer, .name = "ws_push"};
    esp_timer_handle_t timer;
    ESP_ERROR_CHECK(esp_timer_create(&t, &timer));
    return esp_timer_start_periodic(timer, 100 * 1000);
}

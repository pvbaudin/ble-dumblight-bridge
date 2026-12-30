#include "ble_manager.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "light_store.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"

static const char *TAG = "ble";

#define SLOTS (MAX_LIGHTS + 1) /* one spare so a light can be test-blinked before it is added */
#define TICK_MS 50
#define CONNECT_TIMEOUT_MS 6000
#define CONNECT_GRACE_MS 4000 /* then the stack has lost track of the attempt */
#define SETUP_TIMEOUT_MS 10000
#define QUERY_INTERVAL_MS 60000
#define QUERY_TIMEOUT_MS 10000
#define RSSI_INTERVAL_MS 10000
/* iDeal lights */
#define SETTLE_MS 3000 /* they restore their own last state up to 2 s after connecting */
#define ACK_TIMEOUT_MS 1000
#define PAUSE_MS 60
#define IDENT_TIMEOUT_MS 15000
#define IDENT_STEP_MS 500
#define IDENT_STEPS 8

/* From L_CLOSING on there is a connection. L_CLOSING: we asked to close it and wait for the event. */
typedef enum { L_IDLE, L_CONNECTING, L_CLOSING, L_SETUP, L_READY } link_t;

typedef struct {
    bool used, temporary;
    ble_addr_t addr;
    char name[NAME_LEN];
    lw_dev_t dev;

    link_t link;
    uint16_t conn;
    uint16_t svc_end, write_h, write2_h, notify_h, cccd_h;
    uint32_t failures, next_try, deadline;
    int8_t rssi;
    uint32_t rssi_at;

    light_state_t state; /* what users see: includes requests not sent yet */
    light_state_t sent;  /* what the packets sent so far amount to */
    light_req_t pending;
    bool has_pending;
    bool writing;
    uint8_t seq;
    uint32_t query_at;
    bool query_open;
    uint32_t query_deadline;
    bool silent; /* does not answer queries; seen on no light yet, but most models are untested */
    uint16_t write_max; /* bytes per write */
    lw_packet_t packet; /* being sent, in parts when it is longer than that */
    size_t packet_pos;
    /* Lights that are written to without confirmation (iDeal) need pauses and send answers of their own. */
    lw_wait_t wait;
    bool holding;
    uint32_t wait_until, hold_until;
} slot_t;

typedef struct {
    bool used;
    ble_addr_t addr;
    int8_t rssi;
    lw_adv_t adv;
} found_t;

typedef enum {
    E_ADV,
    E_SCAN_DONE,
    E_CONNECTED,
    E_DISCONNECTED,
    E_MTU,
    E_SVC,
    E_CHR,
    E_DSC,
    E_SUBSCRIBED,
    E_WRITTEN,
    E_NOTIFY,
    E_WAKE,
} evt_type_t;

typedef struct {
    uint8_t type;
    uint8_t len;
    uint16_t conn;
    int16_t status; /* NimBLE status; BLE_HS_EDONE ends a discovery */
    int8_t rssi;
    ble_addr_t addr;
    uint16_t h1, h2, uuid;
    uint8_t data[96]; /* a JSON-wrapped EA 81 report is about 90 */
} evt_t;

static QueueHandle_t s_queue;
static SemaphoreHandle_t s_lock;
static ble_listener_t s_listener;
static slot_t s_slots[SLOTS];
static found_t s_found[MAX_FOUND];
static bool s_synced, s_scanning, s_scan_wanted;
static uint32_t s_scan_ms;
static uint8_t s_own_addr_type;
static bool s_lights_dirty, s_scan_dirty;
static volatile bool s_trace;

static struct {
    bool active;
    ble_addr_t addr;
    ident_status_t status;
    uint32_t deadline, next_step;
    int step;
} s_ident;
static bool s_ident_dirty;

#define LOCK() xSemaphoreTake(s_lock, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(s_lock)

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

/* ------------------------------------------------------------------ small helpers */

static void id_of(const ble_addr_t *a, char out[ID_LEN])
{
    snprintf(out, ID_LEN, "%02x%02x%02x%02x%02x%02x", a->val[5], a->val[4], a->val[3], a->val[2], a->val[1],
             a->val[0]);
}

static bool id_matches(const ble_addr_t *a, const char *id)
{
    char s[ID_LEN];
    id_of(a, s);
    return strcmp(s, id) == 0;
}

static slot_t *slot_by_id(const char *id)
{
    for (int i = 0; i < SLOTS; i++)
        if (s_slots[i].used && id_matches(&s_slots[i].addr, id)) return &s_slots[i];
    return NULL;
}

static slot_t *slot_by_conn(uint16_t conn)
{
    for (int i = 0; i < SLOTS; i++)
        if (s_slots[i].used && s_slots[i].link >= L_CLOSING && s_slots[i].conn == conn) return &s_slots[i];
    return NULL;
}

static slot_t *slot_connecting(void)
{
    for (int i = 0; i < SLOTS; i++)
        if (s_slots[i].used && s_slots[i].link == L_CONNECTING) return &s_slots[i];
    return NULL;
}

static found_t *found_by_id(const char *id)
{
    for (int i = 0; i < MAX_FOUND; i++)
        if (s_found[i].used && id_matches(&s_found[i].addr, id)) return &s_found[i];
    return NULL;
}

static bool identifying(const slot_t *s) { return s_ident.active && ble_addr_cmp(&s_ident.addr, &s->addr) == 0; }

static void slot_reset_link(slot_t *s)
{
    s->link = L_IDLE;
    s->conn = BLE_HS_CONN_HANDLE_NONE;
    s->svc_end = s->write_h = s->write2_h = s->notify_h = s->cccd_h = 0;
    s->has_pending = s->writing = s->query_open = s->holding = false;
    s->wait = LW_WAIT_NONE;
}

static slot_t *slot_new(const ble_addr_t *addr, const char *name, const lw_dev_t *dev)
{
    for (int i = 0; i < SLOTS; i++) {
        slot_t *s = &s_slots[i];
        if (s->used) continue;
        memset(s, 0, sizeof(*s));
        s->used = true;
        s->addr = *addr;
        strlcpy(s->name, name, sizeof(s->name));
        s->dev = *dev;
        light_state_init(&s->state, dev);
        s->sent = s->state;
        slot_reset_link(s);
        s->next_try = now_ms();
        return s;
    }
    return NULL;
}

static int permanent_count(void)
{
    int n = 0;
    for (int i = 0; i < SLOTS; i++) n += s_slots[i].used && !s_slots[i].temporary;
    return n;
}

static void slot_view(const slot_t *s, light_view_t *v)
{
    memset(v, 0, sizeof(*v));
    id_of(&s->addr, v->id);
    strlcpy(v->name, s->name, sizeof(v->name));
    for (int i = 0; i < 6; i++) v->addr[i] = s->addr.val[5 - i];
    v->dev = s->dev;
    v->connected = s->link == L_READY && s->state.known;
    v->rssi = s->rssi;
    v->state = s->state;
}

static esp_err_t save_lights(void)
{
    stored_light_t list[MAX_LIGHTS] = {0};
    int n = 0;
    for (int i = 0; i < SLOTS && n < MAX_LIGHTS; i++) {
        const slot_t *s = &s_slots[i];
        if (!s->used || s->temporary) continue;
        stored_light_t *d = &list[n++];
        memcpy(d->addr, s->addr.val, 6);
        d->addr_type = s->addr.type;
        strlcpy(d->name, s->name, sizeof(d->name));
        d->dev = s->dev;
    }
    return light_store_save(list, n);
}

/* ------------------------------------------------------------------ NimBLE callbacks (host task) */

static void post(const evt_t *e)
{
    if (xQueueSend(s_queue, e, pdMS_TO_TICKS(1000)) != pdTRUE) ESP_LOGE(TAG, "event %d lost", e->type);
}

static void wake(void)
{
    evt_t e = {.type = E_WAKE};
    xQueueSend(s_queue, &e, 0); /* a full queue wakes the task anyway */
}

static int on_gap(struct ble_gap_event *ev, void *arg)
{
    evt_t e = {0};
    switch (ev->type) {
    case BLE_GAP_EVENT_DISC: {
        lw_adv_t adv;
        lw_adv_init(&adv);
        /* Neighbours' devices are dropped here; under pressure so are repeats of our own. */
        if (ev->disc.length_data > sizeof(e.data) || !lw_adv_parse(ev->disc.data, ev->disc.length_data, &adv) ||
            uxQueueSpacesAvailable(s_queue) < 12)
            return 0;
        e.type = E_ADV;
        e.addr = ev->disc.addr;
        e.rssi = ev->disc.rssi;
        e.len = ev->disc.length_data;
        memcpy(e.data, ev->disc.data, e.len);
        break;
    }
    case BLE_GAP_EVENT_DISC_COMPLETE: e.type = E_SCAN_DONE; break;
    case BLE_GAP_EVENT_CONNECT:
        e.type = E_CONNECTED;
        e.status = ev->connect.status;
        e.conn = ev->connect.conn_handle;
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        e.type = E_DISCONNECTED;
        e.status = ev->disconnect.reason;
        e.conn = ev->disconnect.conn.conn_handle;
        e.addr = ev->disconnect.conn.peer_id_addr;
        break;
    case BLE_GAP_EVENT_NOTIFY_RX: {
        uint16_t len = OS_MBUF_PKTLEN(ev->notify_rx.om);
        if (len > sizeof(e.data)) len = sizeof(e.data);
        e.type = E_NOTIFY;
        e.conn = ev->notify_rx.conn_handle;
        e.h1 = ev->notify_rx.attr_handle;
        e.len = len;
        os_mbuf_copydata(ev->notify_rx.om, 0, len, e.data);
        break;
    }
    default: return 0;
    }
    post(&e);
    return 0;
}

static int on_mtu(uint16_t conn, const struct ble_gatt_error *err, uint16_t mtu, void *arg)
{
    post(&(evt_t){.type = E_MTU, .conn = conn, .status = err->status, .h1 = mtu});
    return 0;
}

static int on_svc(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_svc *svc, void *arg)
{
    evt_t e = {.type = E_SVC, .conn = conn, .status = err->status};
    if (err->status == 0) {
        e.h1 = svc->start_handle;
        e.h2 = svc->end_handle;
    }
    post(&e);
    return 0;
}

/* iDeal characteristics are d44bc439-abfd-45a2-b575-92541612xxxx; the others are 16 bit. */
static uint16_t short_uuid(const ble_uuid_any_t *u)
{
    static const uint8_t BASE[14] = {0x12, 0x16, 0x54, 0x92, 0x75, 0xB5, 0xA2,
                                     0x45, 0xFD, 0xAB, 0x39, 0xC4, 0x4B, 0xD4};
    if (u->u.type == BLE_UUID_TYPE_128 && memcmp(u->u128.value + 2, BASE, sizeof(BASE)) == 0)
        return (uint16_t)(u->u128.value[1] << 8 | u->u128.value[0]);
    return ble_uuid_u16(&u->u);
}

static int on_chr(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_chr *chr, void *arg)
{
    evt_t e = {.type = E_CHR, .conn = conn, .status = err->status};
    if (err->status == 0) {
        e.h1 = chr->val_handle;
        e.uuid = short_uuid(&chr->uuid);
    }
    post(&e);
    return 0;
}

static int on_dsc(uint16_t conn, const struct ble_gatt_error *err, uint16_t chr_val, const struct ble_gatt_dsc *dsc,
                  void *arg)
{
    evt_t e = {.type = E_DSC, .conn = conn, .status = err->status};
    if (err->status == 0) {
        e.h1 = dsc->handle;
        e.uuid = ble_uuid_u16(&dsc->uuid.u);
    }
    post(&e);
    return 0;
}

static int on_subscribed(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    post(&(evt_t){.type = E_SUBSCRIBED, .conn = conn, .status = err->status});
    return 0;
}

static int on_written(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    post(&(evt_t){.type = E_WRITTEN, .conn = conn, .status = err->status});
    return 0;
}

static void on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &s_own_addr_type);
    s_synced = true;
    wake();
}

static void on_reset(int reason)
{
    ESP_LOGE(TAG, "host reset, reason %d", reason);
    s_synced = false;
}

static void host_task(void *arg)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

/* ------------------------------------------------------------------ manager task, lock held */

static void link_close(slot_t *s)
{
    int rc = s->link >= L_SETUP ? ble_gap_terminate(s->conn, BLE_ERR_REM_USER_CONN_TERM) : 0;
    if (rc == 0 || rc == BLE_HS_EALREADY)
        s->link = L_CLOSING;
    else
        slot_reset_link(s); /* no such connection any more */
    s_lights_dirty = true;
}

static void link_failed(slot_t *s, const char *why, int code)
{
    if (s->link == L_CLOSING) return;
    s->failures++;
    s->next_try = now_ms() + backoff_ms(s->failures);
    ESP_LOGW(TAG, "%s: %s (%d), retry in %u ms", s->name, why, code, (unsigned)backoff_ms(s->failures));
    if (s->link >= L_SETUP) {
        link_close(s);
    } else {
        slot_reset_link(s);
        s_lights_dirty = true;
    }
}

static void check(slot_t *s, const char *step, int rc)
{
    if (rc != 0) link_failed(s, step, rc);
}

static void try_connect(void)
{
    if (!s_synced || s_scanning || s_scan_wanted || slot_connecting()) return;
    uint32_t now = now_ms();
    slot_t *best = NULL;
    for (int i = 0; i < SLOTS; i++) {
        slot_t *s = &s_slots[i];
        if (!s->used || s->link != L_IDLE || !time_reached(now, s->next_try)) continue;
        /* Longest overdue first, so one missing light cannot starve the others. */
        if (!best || (int32_t)(s->next_try - best->next_try) < 0) best = s;
    }
    if (!best) return;
    const struct ble_gap_conn_params p = {
        .scan_itvl = BLE_GAP_SCAN_ITVL_MS(100),
        .scan_window = BLE_GAP_SCAN_WIN_MS(50), /* leaves half the air time to Wi-Fi */
        .itvl_min = BLE_GAP_CONN_ITVL_MS(30),
        .itvl_max = BLE_GAP_CONN_ITVL_MS(50),
        .latency = 0,
        .supervision_timeout = BLE_GAP_SUPERVISION_TIMEOUT_MS(5000),
    };
    int rc = ble_gap_connect(s_own_addr_type, &best->addr, CONNECT_TIMEOUT_MS, &p, on_gap, NULL);
    if (rc == 0) {
        best->link = L_CONNECTING;
        best->deadline = now + CONNECT_TIMEOUT_MS + CONNECT_GRACE_MS;
    } else {
        link_failed(best, "connect refused", rc);
    }
}

static void run_scan(void)
{
    if (!s_scan_wanted || s_scanning || !s_synced) return;
    if (slot_connecting()) {
        ble_gap_conn_cancel(); /* reported as a failed connect; retried after the scan */
        return;
    }
    const struct ble_gap_disc_params p = {
        .itvl = BLE_GAP_SCAN_ITVL_MS(100),
        .window = BLE_GAP_SCAN_WIN_MS(60),
        .passive = 0, /* the name comes in the scan response */
        .filter_duplicates = 0,
    };
    int rc = ble_gap_disc(s_own_addr_type, s_scan_ms, &p, on_gap, NULL);
    s_scan_wanted = false;
    s_scanning = rc == 0;
    s_scan_dirty = true;
    if (rc != 0) ESP_LOGE(TAG, "scan failed: %d", rc);
}

/* Sends the next part of s->packet; false when there is none. */
static bool send_part(slot_t *s)
{
    lw_write_t w;
    if (!lw_write_part(&s->packet, &s->packet_pos, s->write_max, &w)) return false;
    int rc;
    if (s->packet.list) {
        const uint32_t now = now_ms();
        s->wait = w.wait;
        s->wait_until = now + ACK_TIMEOUT_MS;
        s->holding = true;
        s->hold_until = now + PAUSE_MS;
        rc = ble_gattc_write_no_rsp_flat(s->conn, w.second ? s->write2_h : s->write_h, w.data, w.len);
    } else {
        /* With response: gives ordering, flow control and a delivery check in one. */
        rc = ble_gattc_write_flat(s->conn, s->write_h, w.data, w.len, on_written, NULL);
    }
    if (rc == 0)
        s->writing = true;
    else
        link_failed(s, "write failed", rc);
    return true;
}

static void send_packet(slot_t *s, const lw_packet_t *p)
{
    s->packet = *p;
    s->packet_pos = 0;
    send_part(s);
}

static void pump(slot_t *s)
{
    if (s->link != L_READY) return;
    uint32_t now = now_ms();
    if (s->holding) {
        if (!time_reached(now, s->hold_until)) return;
        s->holding = false;
        s->failures = 0;
    }
    if (s->writing) {
        if (!s->packet.list || (s->wait != LW_WAIT_NONE && !time_reached(now, s->wait_until))) return;
        s->writing = false;
        if (send_part(s)) return;
    }
    if (s->has_pending) {
        lw_packet_t p;
        const light_req_t on = {.has_on = true, .on = true};
        const bool power_first = light_needs_power(&s->sent, &s->dev, &s->pending);
        s->has_pending = power_first;
        light_plan(&s->sent, &s->dev, power_first ? &on : &s->pending, &s->seq, now, &p);
        s->state.settle_at = s->sent.settle_at;
        s->state.settling = true;
        s->query_at = s->sent.settle_at; /* confirm once the fade is over */
        send_packet(s, &p);
        return;
    }
    if (!lw_reports(&s->dev)) return;
    if (s->query_open && time_reached(now, s->query_deadline)) {
        if ((s->state.known || lw_tested(&s->dev)) && !s->silent) {
            link_failed(s, "no answer to state query", 0);
            return;
        }
        /* It never answered. Better to control it blindly than not at all; the link itself is supervised. */
        ESP_LOGW(TAG, "%s: does not report its state", s->name);
        s->silent = s->state.known = true;
        s->query_open = false;
        s->failures = 0;
        s_lights_dirty = true;
    }
    if (!s->query_open && time_reached(now, s->query_at)) {
        lw_packet_t p;
        lw_query(&p, &s->dev, ++s->seq);
        s->query_open = true;
        s->query_deadline = now + QUERY_TIMEOUT_MS;
        s->query_at = now + QUERY_INTERVAL_MS;
        send_packet(s, &p);
    }
}

static void submit(slot_t *s, const light_req_t *r)
{
    if (s->has_pending)
        light_req_merge(&s->pending, r);
    else
        s->pending = *r;
    s->has_pending = true;
}

/* ---- identify ---- */

static void ident_end(bool ok)
{
    slot_t *s = NULL;
    for (int i = 0; i < SLOTS; i++)
        if (s_slots[i].used && identifying(&s_slots[i])) s = &s_slots[i];
    s_ident.active = false;
    s_ident.status = ok ? IDENT_DONE : IDENT_FAILED;
    s_ident_dirty = true;
    if (!s || !s->temporary) return;
    if (s->link == L_CONNECTING) ble_gap_conn_cancel();
    if (s->link >= L_SETUP) link_close(s);
    if (s->link == L_IDLE)
        s->used = false; /* otherwise freed when the link reports closed */
}

static void ident_tick(void)
{
    if (!s_ident.active) return;
    uint32_t now = now_ms();
    slot_t *s = NULL;
    for (int i = 0; i < SLOTS; i++)
        if (s_slots[i].used && identifying(&s_slots[i])) s = &s_slots[i];
    if (!s || time_reached(now, s_ident.deadline)) {
        ident_end(false);
        return;
    }
    if (s->link != L_READY || !s->state.known) {
        if (s_ident.step > 0) ident_end(false); /* lost it half way */
        return;
    }
    if (s_ident.step == 0) {
        s_ident.status = IDENT_BLINKING;
        s_ident_dirty = true;
        s_ident.next_step = now;
        s_ident.deadline = now + IDENT_TIMEOUT_MS;
    }
    if (!time_reached(now, s_ident.next_step) || s->has_pending || s->writing) return;

    /* s->state is left alone throughout: it is what gets restored. */
    light_req_t r = {.has_fade = true, .fade = 0};
    if (s_ident.step < IDENT_STEPS) {
        r.has_on = true;
        r.on = s_ident.step % 2 == 0;
        if (r.on && lw_caps(&s->dev).rgb) {
            r.mode = REQ_RGB;
            r.b = 255;
            r.g = s_ident.step % 4 == 0 ? 0 : 255;
        }
        if (r.on) {
            r.has_brightness = true;
            r.brightness = 255;
        }
        s_ident.next_step = now + IDENT_STEP_MS;
    } else if (s_ident.step == IDENT_STEPS) {
        r.mode = s->state.mode == LW_MODE_WHITE    ? REQ_WHITE
                 : s->state.mode == LW_MODE_EFFECT ? REQ_EFFECT
                 : s->state.mode == LW_MODE_DIM    ? REQ_KEEP_MODE
                                                   : REQ_RGB;
        r.kelvin = s->state.mode == LW_MODE_WHITE && lw_caps(&s->dev).color_temp ? s->state.kelvin : 0;
        r.r = s->state.r;
        r.g = s->state.g;
        r.b = s->state.b;
        r.effect = s->state.effect;
        r.has_brightness = r.has_speed = true;
        r.brightness = s->state.brightness;
        r.speed = s->state.effect_speed;
        s_ident.next_step = now + 200;
    } else if (s_ident.step == IDENT_STEPS + 1 && !s->state.on) {
        r.has_on = true;
        s_ident.next_step = now + 200;
    } else {
        ident_end(true);
        return;
    }
    s_ident.step++;
    submit(s, &r);
}

/* ---- events ---- */

static void on_adv(const evt_t *e)
{
    found_t *f = NULL, *weakest = &s_found[0];
    for (int i = 0; i < MAX_FOUND; i++) {
        if (s_found[i].used && ble_addr_cmp(&s_found[i].addr, &e->addr) == 0) {
            f = &s_found[i];
            break;
        }
        if (!s_found[i].used)
            weakest = &s_found[i];
        else if (weakest->used && s_found[i].rssi < weakest->rssi)
            weakest = &s_found[i];
    }
    if (!f) {
        f = weakest;
        f->used = true;
        f->addr = e->addr;
        lw_adv_init(&f->adv);
    }
    f->rssi = e->rssi;
    lw_adv_parse(e->data, e->len, &f->adv);
    s_scan_dirty = true;
}

static const ble_uuid16_t SVC_UUID = BLE_UUID16_INIT(LW_SERVICE_UUID);

static void on_disconnected(slot_t *s, int reason)
{
    ESP_LOGI(TAG, "%s: disconnected (0x%x)", s->name, reason);
    bool was_ready = s->link == L_READY;
    slot_reset_link(s);
    s_lights_dirty = true;
    if (s->temporary && !identifying(s)) {
        s->used = false;
        return;
    }
    /* A drop of a healthy link is retried at once; anything else already has its back-off. */
    if (was_ready && s->failures == 0) s->next_try = now_ms();
}

static void connect_ended(slot_t *s, int status)
{
    if (s->temporary && !identifying(s))
        s->used = false;
    else if (s_scan_wanted) /* we cancelled it ourselves */
        s->link = L_IDLE;
    else
        link_failed(s, "connect failed", status);
}

static void handle(const evt_t *e)
{
    slot_t *s = NULL;
    switch (e->type) {
    case E_WAKE: return;
    case E_ADV: on_adv(e); return;
    case E_SCAN_DONE:
        s_scanning = false;
        s_scan_dirty = true;
        return;
    case E_CONNECTED:
        s = slot_connecting();
        if (!s) {
            if (e->status == 0) ble_gap_terminate(e->conn, BLE_ERR_REM_USER_CONN_TERM);
            return;
        }
        if (e->status != 0) {
            connect_ended(s, e->status);
            return;
        }
        if (s->temporary && !identifying(s)) { /* given up on meanwhile */
            s->link = L_SETUP;
            s->conn = e->conn;
            link_close(s);
            if (s->link == L_IDLE) s->used = false;
            return;
        }
        s->link = L_SETUP;
        s->conn = e->conn;
        s->deadline = now_ms() + SETUP_TIMEOUT_MS;
        /* Our frames are 21 bytes and the default MTU only carries 20. */
        check(s, "MTU exchange", ble_gattc_exchange_mtu(s->conn, on_mtu, NULL));
        return;
    default: break;
    }

    s = slot_by_conn(e->conn);
    if (!s && e->type == E_DISCONNECTED) {
        /* A link that breaks while it is being made is only reported as a disconnect, never as a connect. */
        s = slot_connecting();
        if (s && ble_addr_cmp(&s->addr, &e->addr) == 0) connect_ended(s, e->status);
        return;
    }
    if (!s) return;
    bool setup = s->link == L_SETUP;
    switch (e->type) {
    case E_DISCONNECTED: on_disconnected(s, e->status); break;
    case E_MTU:
        if (!setup) break;
        if (s->dev.flags & LW_DEV_IDEAL) {
            /* Works with the default MTU too. The service is not documented well, so look at all of them. */
            const uint16_t max = e->status == 0 ? e->h1 - 3 : 20;
            s->write_max = max < LW_MAX_PACKET ? max : LW_MAX_PACKET;
            s->svc_end = 0xFFFF;
            check(s, "characteristic discovery", ble_gattc_disc_all_chrs(s->conn, 1, 0xFFFF, on_chr, NULL));
        } else if (e->status != 0 || e->h1 < 4 + LW_MIN_WRITE) {
            link_failed(s, "MTU too small", e->status ? e->status : e->h1);
        } else {
            /* 4 less than the MTU, as the vendor app does */
            s->write_max = e->h1 - 4 < LW_MAX_PACKET ? e->h1 - 4 : LW_MAX_PACKET;
            check(s, "service discovery", ble_gattc_disc_svc_by_uuid(s->conn, &SVC_UUID.u, on_svc, NULL));
        }
        break;
    case E_SVC:
        if (!setup) break;
        if (e->status == 0) {
            s->svc_end = e->h2;
            s->write_h = e->h1; /* start of the service until the characteristics are known */
        } else if (e->status != BLE_HS_EDONE || s->svc_end == 0) {
            link_failed(s, "light service not found", e->status);
        } else {
            uint16_t start = s->write_h;
            s->write_h = 0;
            check(s, "characteristic discovery", ble_gattc_disc_all_chrs(s->conn, start, s->svc_end, on_chr, NULL));
        }
        break;
    case E_CHR:
        if (!setup) break;
        if (e->status == 0) {
            const bool ideal = s->dev.flags & LW_DEV_IDEAL;
            if (e->uuid == (ideal ? 0x9600 : LW_WRITE_UUID)) s->write_h = e->h1;
            if (e->uuid == (ideal ? 0x9601 : LW_NOTIFY_UUID)) s->notify_h = e->h1;
            if (ideal && e->uuid == 0x960A) s->write2_h = e->h1;
        } else if (e->status != BLE_HS_EDONE || !s->write_h || !s->notify_h ||
                   ((s->dev.flags & LW_DEV_IDEAL) && !s->write2_h)) {
            link_failed(s, "characteristics not found", e->status);
        } else {
            check(s, "descriptor discovery", ble_gattc_disc_all_dscs(s->conn, s->notify_h, s->svc_end, on_dsc, NULL));
        }
        break;
    case E_DSC:
        if (!setup) break;
        if (e->status == 0) {
            if (e->uuid == BLE_GATT_DSC_CLT_CFG_UUID16 && !s->cccd_h) s->cccd_h = e->h1;
        } else if (e->status != BLE_HS_EDONE || !s->cccd_h) {
            link_failed(s, "notify descriptor not found", e->status);
        } else {
            static const uint8_t enable[2] = {1, 0};
            check(s, "subscribe", ble_gattc_write_flat(s->conn, s->cccd_h, enable, 2, on_subscribed, NULL));
        }
        break;
    case E_SUBSCRIBED:
        if (!setup) break;
        if (e->status != 0) {
            link_failed(s, "subscribe failed", e->status);
            break;
        }
        ESP_LOGI(TAG, "%s: connected", s->name);
        s->link = L_READY;
        s->state.settling = s->sent.settling = false;
        s->query_at = s->rssi_at = now_ms();
        if (!lw_reports(&s->dev)) {
            s->state.known = s->holding = true;
            s->hold_until = now_ms() + SETTLE_MS;
            s_lights_dirty = true;
        }
        break;
    case E_WRITTEN:
        s->writing = false;
        if (e->status != 0)
            link_failed(s, "write not confirmed", e->status);
        else
            send_part(s);
        break;
    case E_NOTIFY: {
        if (e->h1 != s->notify_h) break;
        lw_state_t rep;
        if (s_trace) {
            printf("rx ");
            for (int i = LW_TRANSPORT_HEADER; i < e->len; i++) printf("%02x ", e->data[i]);
            printf("\n");
        }
        const lw_ack_t ack = lw_ack(&s->dev, s->wait, e->data, e->len);
        if (ack != LW_ACK_NONE) {
            s->wait = LW_WAIT_NONE;
            if (ack == LW_ACK_DONE) s->packet_pos = s->packet.len;
        }
        if (lw_read(&s->dev, e->data, e->len, &rep) != LW_RX_STATE) break;
        s->query_open = s->silent = false;
        s->failures = 0; /* only a light that answers counts as healthy */
        if (identifying(s) && s_ident.step > 0) break;
        if (s->has_pending) break;
        bool first = !s->state.known;
        if (light_report(&s->state, &rep, now_ms()) || first) s_lights_dirty = true;
        if (!s->state.settling) s->sent = s->state;
        break;
    }
    default: break;
    }
}

static void tick(void)
{
    uint32_t now = now_ms();
    for (int i = 0; i < SLOTS; i++) {
        slot_t *s = &s_slots[i];
        if (!s->used) continue;
        if (s->link == L_SETUP && s->deadline && time_reached(now, s->deadline)) {
            s->deadline = 0;
            link_failed(s, "setup timed out", 0);
        }
        if (s->link == L_CONNECTING && time_reached(now, s->deadline) && !ble_gap_conn_active()) {
            connect_ended(s, BLE_HS_ETIMEOUT);
            if (!s->used) continue;
        }
        if (s->link == L_READY && time_reached(now, s->rssi_at)) {
            int8_t rssi;
            if (ble_gap_conn_rssi(s->conn, &rssi) == 0) {
                if (abs(rssi - s->rssi) >= 5) s_lights_dirty = true;
                s->rssi = rssi;
            }
            s->rssi_at = now + RSSI_INTERVAL_MS;
        }
        pump(s);
    }
    ident_tick();
    run_scan();
    try_connect();
}

static void manager_task(void *arg)
{
    evt_t e;
    for (;;) {
        bool got = xQueueReceive(s_queue, &e, pdMS_TO_TICKS(TICK_MS)) == pdTRUE;
        LOCK();
        if (got) handle(&e);
        tick();
        bool lights = s_lights_dirty, scan = s_scan_dirty, ident = s_ident_dirty;
        ident_status_t st = s_ident.status;
        char id[ID_LEN];
        id_of(&s_ident.addr, id);
        s_lights_dirty = s_scan_dirty = s_ident_dirty = false;
        UNLOCK();
        if (s_listener) {
            if (lights) s_listener(BLE_EVT_LIGHTS, NULL, 0);
            if (scan) s_listener(BLE_EVT_SCAN, NULL, 0);
            if (ident) s_listener(BLE_EVT_IDENTIFY, id, st);
        }
    }
}

/* ------------------------------------------------------------------ public API */

esp_err_t ble_manager_start(ble_listener_t listener)
{
    s_listener = listener;
    s_lock = xSemaphoreCreateMutex();
    s_queue = xQueueCreate(32, sizeof(evt_t));
    if (!s_lock || !s_queue) return ESP_ERR_NO_MEM;

    stored_light_t list[MAX_LIGHTS];
    int n = light_store_load(list);
    for (int i = 0; i < n; i++) {
        ble_addr_t a = {.type = list[i].addr_type};
        memcpy(a.val, list[i].addr, 6);
        slot_new(&a, list[i].name, &list[i].dev);
    }
    ESP_LOGI(TAG, "%d stored light(s)", n);

    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) return err;
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_att_set_preferred_mtu(256);
    if (xTaskCreate(manager_task, "ble_mgr", 5120, NULL, 6, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    nimble_port_freertos_init(host_task);
    return ESP_OK;
}

int ble_lights(light_view_t out[MAX_LIGHTS])
{
    int n = 0;
    LOCK();
    for (int i = 0; i < SLOTS && n < MAX_LIGHTS; i++)
        if (s_slots[i].used && !s_slots[i].temporary) slot_view(&s_slots[i], &out[n++]);
    UNLOCK();
    return n;
}

static slot_t *added_slot(const char *id)
{
    slot_t *s = slot_by_id(id);
    return s && !s->temporary ? s : NULL;
}

bool ble_light(const char *id, light_view_t *out)
{
    LOCK();
    slot_t *s = added_slot(id);
    if (s) slot_view(s, out);
    UNLOCK();
    return s != NULL;
}

esp_err_t ble_light_add(const char *id, const char *name, light_view_t *out)
{
    esp_err_t err = ESP_OK;
    LOCK();
    slot_t *s = slot_by_id(id);
    found_t *f = found_by_id(id);
    if (s && !s->temporary) {
        err = ESP_ERR_INVALID_STATE;
    } else if (!f) {
        err = ESP_ERR_NOT_FOUND;
    } else if (!lw_supported(&f->adv.dev)) {
        err = ESP_ERR_NOT_SUPPORTED;
    } else if (permanent_count() >= MAX_LIGHTS) {
        err = ESP_ERR_NO_MEM;
    } else {
        if (!name || !name[0]) name = f->adv.name[0] ? f->adv.name : "Light";
        if (s) { /* being identified: keep the link */
            s->temporary = false;
            strlcpy(s->name, name, sizeof(s->name));
        } else {
            s = slot_new(&f->addr, name, &f->adv.dev);
        }
        if (!s) {
            err = ESP_ERR_NO_MEM;
        } else {
            s->rssi = f->rssi;
            save_lights();
            slot_view(s, out);
            s_lights_dirty = s_scan_dirty = true;
        }
    }
    UNLOCK();
    wake();
    return err;
}

esp_err_t ble_light_rename(const char *id, const char *name, light_view_t *out)
{
    LOCK();
    slot_t *s = added_slot(id);
    if (s) {
        strlcpy(s->name, name, sizeof(s->name));
        save_lights();
        slot_view(s, out);
        s_lights_dirty = true;
    }
    UNLOCK();
    wake();
    return s ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t ble_light_remove(const char *id)
{
    LOCK();
    slot_t *s = added_slot(id);
    if (s) {
        s->temporary = true; /* not stored any more; freed once the link is closed */
        save_lights();
        if (identifying(s)) {
            ident_end(false);
        } else if (s->link == L_IDLE) {
            s->used = false;
        } else if (s->link == L_CONNECTING) {
            ble_gap_conn_cancel();
        } else {
            link_close(s);
            if (s->link == L_IDLE) s->used = false;
        }
        s_lights_dirty = s_scan_dirty = true;
    }
    UNLOCK();
    wake();
    return s ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t ble_light_request(const char *id, const light_req_t *req, light_view_t *out)
{
    esp_err_t err = ESP_OK;
    LOCK();
    slot_t *s = added_slot(id);
    if (!s) {
        err = ESP_ERR_NOT_FOUND;
    } else if (s->link != L_READY || !s->state.known) {
        err = ESP_ERR_INVALID_STATE;
    } else if (identifying(s)) {
        err = ESP_ERR_NOT_FINISHED;
    } else if (light_req_check(req, &s->dev)) {
        err = ESP_ERR_INVALID_ARG;
        slot_view(s, out);
    } else {
        lw_packet_t unused;
        uint8_t seq = 0;
        light_plan(&s->state, &s->dev, req, &seq, now_ms(), &unused); /* only for the resulting state */
        submit(s, req);
        slot_view(s, out);
        s_lights_dirty = true;
    }
    UNLOCK();
    wake();
    return err;
}

esp_err_t ble_identify(const char *id)
{
    esp_err_t err = ESP_OK;
    LOCK();
    slot_t *s = slot_by_id(id);
    if (s_ident.active) {
        err = ESP_ERR_NOT_FINISHED;
    } else {
        found_t *f = found_by_id(id);
        if (!s && !f) {
            err = ESP_ERR_NOT_FOUND;
        } else if (!s && !lw_supported(&f->adv.dev)) {
            err = ESP_ERR_NOT_SUPPORTED;
        } else {
            if (!s) {
                s = slot_new(&f->addr, f->adv.name, &f->adv.dev);
                if (s) s->temporary = true;
            }
            if (!s) {
                err = ESP_ERR_NO_MEM;
            } else {
                s_ident.active = true;
                s_ident.addr = s->addr;
                s_ident.step = 0;
                s_ident.status = IDENT_CONNECTING;
                s_ident.deadline = now_ms() + IDENT_TIMEOUT_MS;
                s_ident_dirty = true;
                if (s->link == L_IDLE) {
                    s->next_try = now_ms();
                    /* Scanning and connecting exclude each other. A cancelled scan sends no event. */
                    if (s_scanning && ble_gap_disc_cancel() == 0) s_scanning = false;
                    s_scan_wanted = false;
                    s_scan_dirty = true;
                }
            }
        }
    }
    UNLOCK();
    wake();
    return err;
}

void ble_scan(uint32_t duration_ms)
{
    LOCK();
    if (!s_scanning) {
        memset(s_found, 0, sizeof(s_found));
        s_scan_ms = duration_ms;
        s_scan_wanted = true;
        s_scan_dirty = true;
    }
    UNLOCK();
    wake();
}

bool ble_scanning(void)
{
    LOCK();
    bool r = s_scanning || s_scan_wanted;
    UNLOCK();
    return r;
}

int ble_found(found_view_t out[MAX_FOUND])
{
    int n = 0;
    LOCK();
    for (int i = 0; i < MAX_FOUND; i++) {
        const found_t *f = &s_found[i];
        if (!f->used) continue;
        int k = n++;
        for (; k > 0 && out[k - 1].rssi < f->rssi; k--) out[k] = out[k - 1];
        found_view_t *v = &out[k];
        memset(v, 0, sizeof(*v));
        id_of(&f->addr, v->id);
        for (int b = 0; b < 6; b++) v->addr[b] = f->addr.val[5 - b];
        v->addr_type = f->addr.type;
        v->rssi = f->rssi;
        v->adv = f->adv;
        v->added = added_slot(v->id) != NULL;
    }
    UNLOCK();
    return n;
}

esp_err_t ble_drop(const char *id)
{
    LOCK();
    slot_t *s = added_slot(id);
    /* Behind the state machine's back, so it looks like the light vanished. */
    int rc = s && s->link == L_READY ? ble_gap_terminate(s->conn, BLE_ERR_REM_USER_CONN_TERM) : -1;
    UNLOCK();
    return rc == 0 ? ESP_OK : ESP_ERR_INVALID_STATE;
}

void ble_trace(bool on) { s_trace = on; }

esp_err_t ble_raw(const char *id, const uint8_t *cmd, size_t len)
{
    if (len == 0 || len > 16) return ESP_ERR_INVALID_SIZE;
    esp_err_t err = ESP_ERR_INVALID_STATE;
    LOCK();
    slot_t *s = added_slot(id);
    if (s && (s->dev.flags & LW_DEV_IDEAL)) {
        err = ESP_ERR_NOT_SUPPORTED;
    } else if (s && s->link == L_READY && !s->writing) {
        lw_packet_t p = {.len = LW_TRANSPORT_HEADER + len + 1};
        const uint8_t head[8] = {0, ++s->seq, 0x80, 0, 0, len + 1, len + 2, cmd[0] == 0x81 ? 0x0A : 0x0B};
        memcpy(p.data, head, 8);
        memcpy(p.data + 8, cmd, len);
        p.data[8 + len] = lw_checksum(cmd, len);
        send_packet(s, &p);
        err = ESP_OK;
    }
    UNLOCK();
    return err;
}

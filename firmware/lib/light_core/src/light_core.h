/*
 * What a light should look like, and which packet gets it there. Pure C, host-tested.
 *
 * The lamp stores the colour already scaled by brightness and reports intermediate values while it fades,
 * so the state shown to users is the requested one; reports from the lamp are only adopted once it has
 * settled and only when they really differ (someone used the vendor app or the button).
 */
#pragma once

#include "lednetwf.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool known; /* false until the first report from the lamp */
    bool on;
    lw_mode_t mode;     /* any but UNKNOWN */
    uint8_t brightness; /* 1-255, kept while off */
    uint8_t r, g, b;    /* full-brightness colour, kept in white/effect mode */
    uint16_t kelvin;    /* for lights with a colour temperature */
    uint16_t effect;
    uint8_t effect_speed; /* 0-100 */
    uint32_t settle_at;   /* ms timestamp: ignore reports before this */
    bool settling;
} light_state_t;

typedef enum { REQ_KEEP_MODE, REQ_RGB, REQ_WHITE, REQ_EFFECT } light_req_mode_t;

typedef struct {
    bool has_on, on;
    bool has_brightness;
    uint8_t brightness;
    light_req_mode_t mode;
    uint8_t r, g, b;
    uint16_t kelvin; /* with REQ_WHITE; 0 keeps the last one */
    uint16_t effect;
    bool has_speed;
    uint8_t speed;
    bool has_fade;
    uint32_t fade; /* 10 ms units */
} light_req_t;

void light_state_init(light_state_t *s, const lw_dev_t *d);
/* NULL if the light can do this, else a message for the client. */
const char *light_req_check(const light_req_t *r, const lw_dev_t *d);
bool light_req_empty(const light_req_t *r);
/* Folds `next` into `pending` as if both had been applied in order. */
void light_req_merge(light_req_t *pending, const light_req_t *next);
/* True if the light has to be switched on with a request of its own before it can carry out *r. */
bool light_needs_power(const light_state_t *s, const lw_dev_t *d, const light_req_t *r);
/* Updates *s to the requested state and builds the one packet that produces it. *seq is advanced. */
void light_plan(light_state_t *s, const lw_dev_t *d, const light_req_t *r, uint8_t *seq, uint32_t now_ms, lw_packet_t *out);
/* Feeds a report from the lamp. Returns true if the visible state changed. */
bool light_report(light_state_t *s, const lw_state_t *rep, uint32_t now_ms);
/* Wrap-safe "now is at or after t". */
static inline bool time_reached(uint32_t now, uint32_t t) { return (int32_t)(now - t) >= 0; }

/* ---- snapshots handed to the API layer ---- */

#define MAX_LIGHTS 4
#define MAX_FOUND 16
#define NAME_LEN 33 /* 32 bytes + NUL */
#define ID_LEN 13   /* 12 hex digits + NUL */

typedef struct {
    char id[ID_LEN];
    char name[NAME_LEN];
    uint8_t addr[6]; /* most significant byte first */
    lw_dev_t dev;
    bool connected;
    int8_t rssi;
    light_state_t state;
} light_view_t;

typedef struct {
    char id[ID_LEN];
    uint8_t addr[6];
    uint8_t addr_type;
    int8_t rssi;
    lw_adv_t adv;
    bool added;
} found_view_t;

uint8_t light_pct(uint8_t brightness); /* 1-255 as seen -> 1-100 as sent to the lamp */
uint32_t backoff_ms(uint32_t failures); /* reconnect delay after n consecutive failures */

#ifdef __cplusplus
}
#endif

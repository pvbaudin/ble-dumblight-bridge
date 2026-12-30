/* The part of the Philips Hue bridge interface that Alexa uses (docs/API.md, "Hue emulation"). Host-tested; no
 * platform dependencies. */
#pragma once

#include "cJSON.h"
#include "light_core.h"

#define HUE_USER "dumblight" /* the one user name we hand out; any other is accepted for lights too */

typedef enum {
    HUE_NONE, /* not a Hue request */
    HUE_PAIR,
    HUE_NO_USER,
    HUE_ALL,
    HUE_CONFIG,
    HUE_GROUPS,
    HUE_LIGHTS,
    HUE_LIGHT,
    HUE_SET,
} hue_route_t;

typedef enum { HUE_M_GET, HUE_M_POST, HUE_M_PUT, HUE_M_OTHER } hue_method_t;

/* The colour a client asked for. It is reported back unrounded for as long as the light still has it: Alexa
 * compares, and calls a light broken when the numbers differ. */
typedef struct {
    uint32_t number;
    uint8_t r, g, b;
    uint16_t hue;
    uint8_t sat;
} hue_memo_t;

/* `path` is what follows "/api", without the query. *number is set for HUE_LIGHT and HUE_SET. */
hue_route_t hue_route(hue_method_t method, const char *path, uint32_t *number);
/* Stays the same when other lights come and go. */
uint32_t hue_number(const light_view_t *v);
const light_view_t *hue_find(const light_view_t *v, int n, uint32_t number);

/* NULL on success, else a message. Things the light cannot do are left out; *out may end up empty. */
const char *hue_parse_state(const cJSON *body, const lw_dev_t *dev, light_req_t *out);
void hue_remember(hue_memo_t memo[MAX_LIGHTS], uint32_t number, const cJSON *body, const light_req_t *req);

cJSON *hue_light(const light_view_t *v, const hue_memo_t memo[MAX_LIGHTS]);
cJSON *hue_lights(const light_view_t *v, int n, const hue_memo_t memo[MAX_LIGHTS]);
cJSON *hue_config(const char *id, const char *ip);
cJSON *hue_paired(void);
cJSON *hue_success(uint32_t number, const cJSON *body);
cJSON *hue_error(int type, const char *address, const char *description);

/* Both return the length, or 0 if there is nothing to say or it does not fit. `id` is the Wi-Fi MAC. */
size_t hue_description(const char *id, const char *ip, char *out, size_t cap);
size_t hue_ssdp_reply(const char *query, size_t len, const char *id, const char *ip, char *out, size_t cap);

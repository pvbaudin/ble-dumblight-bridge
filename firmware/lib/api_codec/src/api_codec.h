/* JSON <-> structs for the HTTP API (docs/API.md). Host-tested; no platform dependencies. */
#pragma once

#include "cJSON.h"
#include "light_core.h"

/* Parsers return NULL on success, else a message for the client. */
const char *api_parse_state(const cJSON *body, light_req_t *out);
/* Required 1-32 byte UTF-8 string without control characters. */
const char *api_parse_name(const cJSON *body, const char *key, char out[NAME_LEN]);
/* "AA:BB:CC:DD:EE:FF" (any case, separators optional) -> light id. */
bool api_parse_address(const char *address, char id[ID_LEN]);

cJSON *api_light(const light_view_t *v);
cJSON *api_lights(const light_view_t *v, int n); /* bare array */
cJSON *api_found(const found_view_t *v, int n);  /* bare array */
cJSON *api_effects(const lw_dev_t *d);           /* {"effects": [...]} */
void api_format_address(const char *id, char out[18]);

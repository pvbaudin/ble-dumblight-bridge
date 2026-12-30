#include "api_codec.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------------ parsing */

static bool get_int(const cJSON *item, int min, int max, int *out)
{
    if (!cJSON_IsNumber(item) || floor(item->valuedouble) != item->valuedouble || item->valuedouble < min ||
        item->valuedouble > max)
        return false;
    *out = (int)item->valuedouble;
    return true;
}

const char *api_parse_state(const cJSON *body, light_req_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!cJSON_IsObject(body)) return "expected a JSON object";
    const cJSON *i;
    int v, modes = 0;

    if ((i = cJSON_GetObjectItemCaseSensitive(body, "on"))) {
        if (!cJSON_IsBool(i)) return "on must be true or false";
        out->has_on = true;
        out->on = cJSON_IsTrue(i);
    }
    if ((i = cJSON_GetObjectItemCaseSensitive(body, "brightness"))) {
        if (!get_int(i, 1, 255, &v)) return "brightness must be an integer 1-255";
        out->has_brightness = true;
        out->brightness = v;
    }
    if ((i = cJSON_GetObjectItemCaseSensitive(body, "rgb"))) {
        int c[3];
        if (!cJSON_IsArray(i) || cJSON_GetArraySize(i) != 3) return "rgb must be [r, g, b]";
        for (int k = 0; k < 3; k++)
            if (!get_int(cJSON_GetArrayItem(i, k), 0, 255, &c[k])) return "rgb values must be integers 0-255";
        out->mode = REQ_RGB;
        out->r = c[0];
        out->g = c[1];
        out->b = c[2];
        modes++;
    }
    if ((i = cJSON_GetObjectItemCaseSensitive(body, "white"))) {
        if (!cJSON_IsTrue(i)) return "white must be true";
        out->mode = REQ_WHITE;
        modes++;
    }
    if ((i = cJSON_GetObjectItemCaseSensitive(body, "color_temp"))) {
        if (!get_int(i, 1000, 12000, &v)) return "color_temp must be an integer, in kelvin";
        out->mode = REQ_WHITE;
        out->kelvin = v < LW_KELVIN_MIN ? LW_KELVIN_MIN : v > LW_KELVIN_MAX ? LW_KELVIN_MAX : v;
        modes++;
    }
    if ((i = cJSON_GetObjectItemCaseSensitive(body, "effect"))) {
        if (!get_int(i, 1, 999, &v)) return "effect must be the id of an effect";
        out->mode = REQ_EFFECT;
        out->effect = v;
        modes++;
    }
    if (modes > 1) return "rgb, white, color_temp and effect are mutually exclusive";
    if ((i = cJSON_GetObjectItemCaseSensitive(body, "effect_speed"))) {
        if (!get_int(i, 0, 100, &v)) return "effect_speed must be an integer 0-100";
        out->has_speed = true;
        out->speed = v;
    }
    if ((i = cJSON_GetObjectItemCaseSensitive(body, "transition"))) {
        if (!cJSON_IsNumber(i) || !(i->valuedouble >= 0 && i->valuedouble <= 600))
            return "transition must be 0-600 seconds";
        out->has_fade = true;
        out->fade = (uint32_t)lround(i->valuedouble * 100);
    }
    if (light_req_empty(out)) return "nothing to change";
    return NULL;
}

/* Strict enough to keep malformed bytes out of the JSON we send; rejects control characters. */
static bool valid_utf8(const char *s)
{
    const uint8_t *p = (const uint8_t *)s;
    while (*p) {
        int extra;
        if (*p < 0x20 || *p == 0x7F) return false;
        if (*p < 0x80)
            extra = 0;
        else if (*p >= 0xC2 && *p <= 0xDF)
            extra = 1;
        else if ((*p & 0xF0) == 0xE0)
            extra = 2;
        else if (*p >= 0xF0 && *p <= 0xF4)
            extra = 3;
        else
            return false;
        p++;
        while (extra--)
            if ((*p++ & 0xC0) != 0x80) return false;
    }
    return true;
}

const char *api_parse_name(const cJSON *body, const char *key, char out[NAME_LEN])
{
    const cJSON *i = cJSON_GetObjectItemCaseSensitive(body, key);
    if (!cJSON_IsString(i)) return "name must be a string";
    size_t n = strlen(i->valuestring);
    if (n < 1 || n >= NAME_LEN) return "name must be 1-32 bytes";
    if (!valid_utf8(i->valuestring)) return "name contains invalid characters";
    memcpy(out, i->valuestring, n + 1);
    return NULL;
}

bool api_parse_address(const char *a, char id[ID_LEN])
{
    int n = 0;
    for (; *a; a++) {
        char c = *a;
        if (c == ':' || c == '-') continue;
        if (c >= 'A' && c <= 'F') c += 32;
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) || n >= 12) return false;
        id[n++] = c;
    }
    id[n] = '\0';
    return n == 12;
}

/* ------------------------------------------------------------------ serialising */

void api_format_address(const char *id, char out[18])
{
    char *p = out;
    for (int i = 0; i < 12; i++) {
        if (i && i % 2 == 0) *p++ = ':';
        *p++ = id[i] >= 'a' ? id[i] - 32 : id[i];
    }
    *p = '\0';
}

cJSON *api_light(const light_view_t *v)
{
    char buf[18];
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "id", v->id);
    api_format_address(v->id, buf);
    cJSON_AddStringToObject(o, "address", buf);
    cJSON_AddStringToObject(o, "name", v->name);
    cJSON_AddStringToObject(o, "model", lw_model_name(&v->dev));
    cJSON_AddNumberToObject(o, "product_id", v->dev.product_id);
    snprintf(buf, sizeof(buf), "%02X.%02X", v->dev.fw_version, v->dev.led_version); /* as the vendor app shows it */
    cJSON_AddStringToObject(o, "firmware", buf);
    cJSON_AddNumberToObject(o, "ble_version", v->dev.ble_version);
    cJSON_AddBoolToObject(o, "tested", lw_tested(&v->dev));
    const lw_caps_t caps = lw_caps(&v->dev);
    cJSON *modes = cJSON_AddArrayToObject(o, "modes");
    if (caps.rgb) cJSON_AddItemToArray(modes, cJSON_CreateString("rgb"));
    if (caps.white) cJSON_AddItemToArray(modes, cJSON_CreateString("white"));
    if (caps.color_temp) cJSON_AddItemToArray(modes, cJSON_CreateString("color_temp"));
    if (caps.effects) cJSON_AddItemToArray(modes, cJSON_CreateString("effect"));
    cJSON_AddBoolToObject(o, "fades", caps.fades);
    cJSON_AddBoolToObject(o, "connected", v->connected);
    cJSON_AddNumberToObject(o, "rssi", v->rssi);
    const light_state_t *s = &v->state;
    if (!s->known) {
        cJSON_AddNullToObject(o, "state");
        return o;
    }
    cJSON *st = cJSON_AddObjectToObject(o, "state");
    cJSON_AddBoolToObject(st, "on", s->on);
    cJSON_AddStringToObject(st, "mode",
                            s->mode == LW_MODE_WHITE    ? (caps.color_temp ? "color_temp" : "white")
                            : s->mode == LW_MODE_EFFECT ? "effect"
                            : s->mode == LW_MODE_DIM    ? "brightness"
                                                        : "rgb");
    cJSON_AddNumberToObject(st, "brightness", s->brightness);
    cJSON_AddItemToObject(st, "rgb", cJSON_CreateIntArray((const int[]){s->r, s->g, s->b}, 3));
    if (caps.color_temp) cJSON_AddNumberToObject(st, "color_temp", s->kelvin);
    if (s->mode == LW_MODE_EFFECT)
        cJSON_AddNumberToObject(st, "effect", s->effect);
    else
        cJSON_AddNullToObject(st, "effect");
    cJSON_AddNumberToObject(st, "effect_speed", s->effect_speed);
    return o;
}

cJSON *api_lights(const light_view_t *v, int n)
{
    cJSON *a = cJSON_CreateArray();
    for (int i = 0; i < n; i++) cJSON_AddItemToArray(a, api_light(&v[i]));
    return a;
}

cJSON *api_found(const found_view_t *v, int n)
{
    cJSON *a = cJSON_CreateArray();
    for (int i = 0; i < n; i++, v++) {
        char addr[18];
        cJSON *o = cJSON_CreateObject();
        api_format_address(v->id, addr);
        cJSON_AddStringToObject(o, "address", addr);
        cJSON_AddStringToObject(o, "id", v->id);
        cJSON_AddStringToObject(o, "name", v->adv.name);
        cJSON_AddNumberToObject(o, "rssi", v->rssi);
        bool known = v->adv.dev.product_id != LW_PRODUCT_UNKNOWN;
        cJSON_AddItemToObject(o, "product_id", known ? cJSON_CreateNumber(v->adv.dev.product_id) : cJSON_CreateNull());
        cJSON_AddStringToObject(o, "model", lw_model_name(&v->adv.dev));
        cJSON_AddItemToObject(o, "ble_version",
                              v->adv.has_ident ? cJSON_CreateNumber(v->adv.dev.ble_version) : cJSON_CreateNull());
        cJSON_AddBoolToObject(o, "supported", lw_supported(&v->adv.dev));
        cJSON_AddBoolToObject(o, "tested", lw_tested(&v->adv.dev));
        cJSON_AddBoolToObject(o, "added", v->added);
        cJSON_AddItemToArray(a, o);
    }
    return a;
}

cJSON *api_effects(const lw_dev_t *d)
{
    cJSON *o = cJSON_CreateObject();
    cJSON *a = cJSON_AddArrayToObject(o, "effects");
    lw_effect_t fx;
    for (int pos = 0; lw_effect_next(d, &pos, &fx);) {
        cJSON *e = cJSON_CreateObject();
        cJSON_AddNumberToObject(e, "id", fx.id);
        cJSON_AddStringToObject(e, "name", fx.name);
        cJSON_AddItemToArray(a, e);
    }
    return o;
}

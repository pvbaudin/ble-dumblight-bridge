/*
 * Which command each kind of light needs. Only product 0x27 has been tried on hardware; everything else follows
 * https://github.com/8none1/lednetwf_ble, and firmware/test/test_models compares the packets with that project's.
 */
#include <stdio.h>
#include <string.h>

#include "ideal_led.h"
#include "lednetwf.h"
#include "lw_data.h"

#define DUAL_COLOUR 73
#define FADE_POWER 50 /* fixed on models without fades of their own */

typedef struct {
    const lw_model_t *model; /* NULL for the IOTBT families */
    lw_family_t family;
    lw_fx_t fx;
    uint8_t caps;
} kind_t;

static const lw_model_t *find_model(uint16_t id)
{
    for (int i = 0; i < LW_MODEL_COUNT; i++)
        if (LW_MODELS[i].id == id) return &LW_MODELS[i];
    return NULL;
}

static bool is_ideal(const lw_dev_t *d) { return d->flags & LW_DEV_IDEAL; }

static bool is_iotbt(const lw_dev_t *d) { return d->flags & LW_DEV_IOTBT; }

/* The unified command set: native fades, brightness kept apart from the colour. */
static bool is_unified(const lw_dev_t *d) { return !is_iotbt(d) && !is_ideal(d) && d->product_id == 0x27 && d->ble_version >= 5; }

static bool kind(const lw_dev_t *d, kind_t *k)
{
    memset(k, 0, sizeof(*k));
    if (is_ideal(d)) {
        k->fx = LW_FX_IDEAL;
        k->caps = LW_RGB;
        return il_kind(d) != IL_NONE;
    }
    if (!is_iotbt(d)) {
        k->model = find_model(d->product_id);
        if (!k->model) return false;
        k->fx = k->model->fx;
        k->caps = k->model->caps;
        return true;
    }
    /* Products the table does not list are told apart by a bit in the advertisement. */
    k->family = d->flags & LW_DEV_SEGMENT_BIT ? LW_FAM_SEGMENT : LW_FAM_CURTAIN;
    for (int i = 0; i < LW_FAMILY_ID_COUNT; i++)
        if (LW_FAMILY_IDS[i].id == d->product_id) k->family = LW_FAMILY_IDS[i].family;
    k->caps = LW_RGB;
    switch (k->family) {
    case LW_FAM_SEGMENT:
        k->fx = LW_FX_SEGMENT;
        if (d->product_id == 170) k->caps |= LW_WARM;
        break;
    case LW_FAM_E0:
        k->fx = LW_FX_E0;
        if (d->product_id == 88 || d->product_id == 134) k->caps |= LW_WARM;
        break;
    default:
        k->fx = d->product_id == DUAL_COLOUR ? LW_FX_DUAL : LW_FX_CURTAIN;
        if (k->fx == LW_FX_DUAL) k->caps = 0;
    }
    return d->product_id != LW_PRODUCT_UNKNOWN;
}

bool lw_supported(const lw_dev_t *d)
{
    kind_t k;
    return kind(d, &k);
}

bool lw_tested(const lw_dev_t *d) { return is_unified(d); }

const char *lw_model_name(const lw_dev_t *d)
{
    static const char *const FAMILY[] = {"IOTBT curtain", "IOTBT segment", "IOTBT v3", "IOTBT string"};
    kind_t k;
    if (!kind(d, &k)) return "";
    if (is_ideal(d)) return d->product_id == 0x0D ? "iDeal tree" : il_kind(d) == IL_SCREEN ? "iDeal curtain" : "iDeal strip";
    return k.model ? k.model->name : FAMILY[k.family];
}

lw_caps_t lw_caps(const lw_dev_t *d)
{
    kind_t k;
    if (!kind(d, &k)) return (lw_caps_t){0};
    return (lw_caps_t){
        .rgb = k.caps & LW_RGB,
        .white = (k.caps & (LW_WARM | LW_COOL)) == LW_WARM,
        .color_temp = k.caps & LW_COOL,
        .effects = k.fx != LW_FX_NONE,
        .fades = is_unified(d),
    };
}

bool lw_colour_switches_on(const lw_dev_t *d) { return is_unified(d); }

bool lw_reports(const lw_dev_t *d) { return !is_ideal(d); }

bool lw_has_levels(const lw_dev_t *d) { return is_ideal(d) && il_kind(d) == IL_SCREEN; }

void lw_levels(lw_packet_t *p, const lw_dev_t *d, uint8_t speed_pct, uint8_t pct)
{
    (void)d; /* only one kind has them */
    il_levels(p, speed_pct, pct);
}

lw_ack_t lw_ack(const lw_dev_t *d, lw_wait_t wait, const uint8_t *data, size_t len)
{
    return is_ideal(d) ? il_ack(wait, data, len) : LW_ACK_NONE;
}

/* ------------------------------------------------------------------ packets */

static uint8_t clamp(int v, int lo, int hi) { return (uint8_t)(v < lo ? lo : v > hi ? hi : v); }

static uint8_t scale(uint8_t c, uint8_t pct)
{
    uint8_t v = (uint8_t)((c * pct + 50) / 100);
    return v || !c || !pct ? v : 1; /* a dim light must not turn black */
}

static void send(lw_packet_t *p, uint8_t seq, const uint8_t *cmd, uint8_t n, uint8_t family)
{
    lw_frame(p, seq, cmd, n, family);
}

static void send_sum(lw_packet_t *p, uint8_t seq, const uint8_t *cmd, uint8_t n)
{
    uint8_t b[16];
    memcpy(b, cmd, n);
    b[n] = lw_checksum(cmd, n);
    lw_frame(p, seq, b, n + 1, 0x0B);
}

#define SEND(family, ...) \
    do { \
        const uint8_t c_[] = {__VA_ARGS__}; \
        send(p, seq, c_, sizeof(c_), family); \
    } while (0)
#define SEND_SUM(...) \
    do { \
        const uint8_t c_[] = {__VA_ARGS__}; \
        send_sum(p, seq, c_, sizeof(c_)); \
    } while (0)

void lw_power(lw_packet_t *p, const lw_dev_t *d, uint8_t seq, bool on, uint32_t fade)
{
    kind_t k;
    kind(d, &k);
    const uint8_t v = on ? 0x23 : 0x24;
    if (is_ideal(d))
        il_power(p, il_kind(d), on);
    else if (is_iotbt(d) && k.family == LW_FAM_E0)
        SEND(0x0A, 0xE0, 0x01, 0x00, v, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    else if (is_iotbt(d) && k.family != LW_FAM_SEGMENT)
        SEND(0x0A, 0x71, v);
    else if (k.model && (k.model->power_3b == 255 ||
                         ((d->flags & LW_DEV_VERSION_KNOWN) && d->led_version < k.model->power_3b)))
        SEND_SUM(0x71, v, 0x0F);
    else
        lw_build_power(p, seq, on, is_unified(d) ? fade : FADE_POWER);
}

static void pack_hs(uint8_t r, uint8_t g, uint8_t b, uint8_t out[2])
{
    uint16_t h;
    uint8_t s;
    lw_rgb_to_hs(r, g, b, &h, &s);
    out[0] = (uint8_t)(h >> 1);
    out[1] = (uint8_t)(h << 7 | s);
}

static void curtain_rgb(lw_packet_t *p, uint8_t seq, int r, int g, int b, uint8_t pct)
{
    int max = r > g ? (r > b ? r : b) : (g > b ? g : b);
    int min = r < g ? (r < b ? r : b) : (g < b ? g : b);
    int d = max - min, hue = 0;
    if (d) {
        if (max == r)
            hue = (20 * (g - b) + (g < b ? 120 * d : 0)) / d;
        else if (max == g)
            hue = (20 * (b - r) + 40 * d) / d;
        else
            hue = (20 * (r - g) + 80 * d) / d;
    }
    int sat = max ? 15 * d / max : 0;
    int val = clamp(31 * pct / 100, 1, 31);
    uint16_t w = (uint16_t)((hue & 0x7F) << 9 | sat << 5 | val);
    SEND(0x0A, 0xE2, 0x0B, w >> 8, w & 0xFF);
}

void lw_rgb(lw_packet_t *p, const lw_dev_t *d, uint8_t seq, uint8_t r, uint8_t g, uint8_t b, uint8_t pct, uint32_t fade)
{
    kind_t k;
    kind(d, &k);
    pct = clamp(pct, 1, 100);
    if (is_ideal(d)) {
        il_rgb(p, il_kind(d), r, g, b, pct);
        return;
    }
    uint8_t hs[2];
    pack_hs(r, g, b, hs);
    if (is_iotbt(d)) {
        if (k.family == LW_FAM_SEGMENT) {
            uint8_t c[7 + 20 * 4] = {0xE1, 0x03, 0x00, 20, 0x00, 0x00, 20};
            for (int i = 0; i < 20; i++) memcpy(c + 7 + 4 * i, (const uint8_t[]){0xA1, hs[0], hs[1], pct}, 4);
            send(p, seq, c, sizeof(c), 0x0B);
        } else if (k.family == LW_FAM_CURTAIN) {
            curtain_rgb(p, seq, r, g, b, pct);
        } else {
            SEND(0x0A, 0xE0, 0x01, 0x00, k.family == LW_FAM_E0 ? 0xC1 : 0xA1, hs[0], hs[1], pct, 0, 0, 0, 0, 0x14, 0, 0);
        }
        return;
    }
    if (is_unified(d) || !k.model || k.model->colour == LW_C_3B) {
        lw_build_rgb(p, seq, r, g, b, pct, is_unified(d) ? fade : 0);
        return;
    }
    r = scale(r, pct);
    g = scale(g, pct);
    b = scale(b, pct);
    switch (k.model->colour) {
    case LW_C_31_RGB: SEND_SUM(0x31, r, g, b, 0x00, 0x00, 0x0F); break;
    case LW_C_31_RGBW: SEND_SUM(0x31, r, g, b, 0x00, 0xF0, 0x0F); break;
    case LW_C_46: SEND_SUM(0x46, r, g, b, 0x00, 0x00); break;
    default: SEND_SUM(0x31, r, g, b, 0x00, 0x00, 0xF0, 0x0F);
    }
}

static bool uses_31(const lw_dev_t *d, const kind_t *k)
{
    return !is_iotbt(d) && !is_unified(d) && k->model && (k->fx == LW_FX_CLASSIC_61 || k->fx == LW_FX_CLASSIC_38);
}

void lw_white(lw_packet_t *p, const lw_dev_t *d, uint8_t seq, uint8_t pct, uint32_t fade)
{
    kind_t k;
    kind(d, &k);
    pct = clamp(pct, 1, 100);
    if (is_iotbt(d)) {
        const uint8_t mode = k.family == LW_FAM_E0 ? 0xC1 : 0xB1;
        SEND(0x0A, 0xE0, 0x01, 0x00, mode, 0, 0, 0, 0, pct, 0, 0, 0x14, 0, 0);
    } else if (uses_31(d, &k)) {
        const uint8_t level = scale(255, pct);
        if (k.model->colour == LW_C_31_RGBW)
            SEND_SUM(0x31, 0, 0, 0, level, 0x0F, 0x0F);
        else
            SEND_SUM(0x31, 0, 0, 0, level, 0x00, 0x0F, 0x0F);
    } else {
        lw_build_white(p, seq, pct, is_unified(d) ? fade : 0);
    }
}

void lw_color_temp(lw_packet_t *p, const lw_dev_t *d, uint8_t seq, uint16_t kelvin, uint8_t pct)
{
    kind_t k;
    kind(d, &k);
    pct = clamp(pct, 1, 100);
    if (kelvin < LW_KELVIN_MIN) kelvin = LW_KELVIN_MIN;
    if (kelvin > LW_KELVIN_MAX) kelvin = LW_KELVIN_MAX;
    const uint32_t range = LW_KELVIN_MAX - LW_KELVIN_MIN, cool = kelvin - LW_KELVIN_MIN;
    if (uses_31(d, &k)) {
        const uint8_t level = scale(255, pct);
        SEND_SUM(0x31, 0, 0, 0, (uint8_t)(level * (range - cool) / range), (uint8_t)(level * cool / range), 0x0F, 0x0F);
    } else {
        SEND_SUM(0x3B, 0xB1, 0, 0, 0, (uint8_t)(cool * 100 / range), pct, 0, 0, 0, 0, 0);
    }
}

void lw_brightness(lw_packet_t *p, const lw_dev_t *d, uint8_t seq, uint8_t pct)
{
    if (is_iotbt(d)) /* dual colour: effect 1 is plain warm white */
        lw_effect(p, d, seq, 1, 50, pct);
    else
        lw_build_brightness(p, seq, clamp(pct, 1, 100), 0);
}

void lw_query(lw_packet_t *p, const lw_dev_t *d, uint8_t seq)
{
    if (is_iotbt(d))
        SEND(0x0A, 0xEA, 0x81, 0x8A, 0x8B);
    else
        lw_build_query(p, seq);
}

/* ------------------------------------------------------------------ effects */

static const lw_e0_t *e0_row(const lw_dev_t *d)
{
    for (int i = 1; i < LW_E0_COUNT; i++)
        if (LW_E0[i].id == d->product_id && d->led_version >= LW_E0[i].min_version) return &LW_E0[i];
    return &LW_E0[0];
}

/* The i-th entry of the effect list, before leaving out what a product does not have. False at the end. */
static bool raw_effect(const lw_dev_t *d, const kind_t *k, int i, lw_effect_t *out, const char **hex)
{
    int numbered = 0;
    *hex = NULL;
    out->id = (uint16_t)(i + 1);
    out->name[0] = '\0';
    const char *name = NULL;
    switch (k->fx) {
    case LW_FX_NONE: return false;
    case LW_FX_IDEAL:
        out->id = il_effect_at(il_kind(d), i);
        if (!out->id) return false;
        snprintf(out->name, sizeof(out->name), "Effect %02d", out->id);
        return true;
    case LW_FX_CLASSIC_61:
    case LW_FX_CLASSIC_38:
        out->id = (uint16_t)(LW_EFFECT_FIRST + i);
        name = out->id <= LW_EFFECT_LAST ? lw_effect_name((uint8_t)out->id) : NULL;
        break;
    case LW_FX_RING:
    case LW_FX_DUAL: {
        const lw_name_t *t = k->fx == LW_FX_RING ? LW_RING_NAMES : LW_DUAL_NAMES;
        if (i >= (k->fx == LW_FX_RING ? LW_RING_NAME_COUNT : LW_DUAL_NAME_COUNT)) return false;
        out->id = t[i].id;
        name = t[i].name;
        break;
    }
    case LW_FX_SEGMENT:
    case LW_FX_E0: {
        const lw_e0_t *e = e0_row(d);
        const lw_scene_t *t = k->fx == LW_FX_E0 ? e->scenes : LW_SEGMENT_SCENES;
        if (i >= (k->fx == LW_FX_E0 ? e->count : LW_SEGMENT_SCENE_COUNT)) return false;
        out->id = t[i].id;
        name = t[i].name;
        *hex = t[i].hex;
        break;
    }
    case LW_FX_STRIP:
        numbered = 99;
        if (i == 99) {
            out->id = 255;
            name = "Cycle Modes";
        }
        break;
    case LW_FX_100:
    case LW_FX_100_38: numbered = 100; break;
    case LW_FX_300: numbered = 300; break;
    case LW_FX_CURTAIN: numbered = d->product_id == 194 ? 17 : 12; break;
    }
    if (name)
        snprintf(out->name, sizeof(out->name), "%s", name);
    else if (i < numbered)
        snprintf(out->name, sizeof(out->name), "Effect %d", i + 1);
    else
        return false;
    return true;
}

static bool visible(const lw_dev_t *d, const kind_t *k, uint16_t id)
{
    if (k->fx != LW_FX_E0) return true;
    return id < 128 && (e0_row(d)->visible[id / 32] >> (id % 32) & 1);
}

bool lw_effect_next(const lw_dev_t *d, int *pos, lw_effect_t *out)
{
    kind_t k;
    const char *hex;
    if (!kind(d, &k)) return false;
    while (raw_effect(d, &k, *pos, out, &hex)) {
        ++*pos;
        if (visible(d, &k, out->id)) return true;
    }
    return false;
}

static bool find_effect(const lw_dev_t *d, const kind_t *k, uint16_t id, const char **hex)
{
    lw_effect_t e;
    for (int i = 0; raw_effect(d, k, i, &e, hex); i++)
        if (e.id == id) return visible(d, k, id);
    return false;
}

bool lw_effect_exists(const lw_dev_t *d, uint16_t id)
{
    kind_t k;
    const char *hex;
    return kind(d, &k) && find_effect(d, &k, id, &hex);
}

static uint8_t nibble(char c) { return (uint8_t)(c <= '9' ? c - '0' : c - 'a' + 10); }

void lw_effect(lw_packet_t *p, const lw_dev_t *d, uint8_t seq, uint16_t id, uint8_t speed_pct, uint8_t pct)
{
    kind_t k;
    const char *hex = NULL;
    kind(d, &k);
    pct = clamp(pct, 1, 100);
    const uint8_t speed = clamp(speed_pct, 1, 100), raw = lw_speed_to_raw(speed_pct), n = (uint8_t)id;
    switch (k.fx) {
    case LW_FX_IDEAL: il_effect(p, il_kind(d), id, speed_pct, pct); break;
    case LW_FX_CLASSIC_61:
    case LW_FX_CLASSIC_38: {
        const uint8_t v = d->flags & LW_DEV_VERSION_KNOWN ? d->led_version : d->ble_version;
        if (!is_unified(d) && v >= k.model->scene_e0)
            SEND(0x0B, 0xE0, 0x02, 0x00, n, clamp(speed_pct, 0, 100), pct);
        else if (is_unified(d) || k.fx == LW_FX_CLASSIC_38 || v >= k.model->scene_38)
            lw_build_effect(p, seq, n, speed_pct, pct);
        else
            SEND_SUM(0x61, n, raw, 0x0F);
        break;
    }
    case LW_FX_RING: SEND(0x0B, 0x38, n, speed, pct); break;
    case LW_FX_100_38: SEND_SUM(0x38, n, raw, pct); break;
    case LW_FX_300: SEND_SUM(0x61, (id + 99) >> 8, (id + 99) & 0xFF, speed, 0x0F); break;
    case LW_FX_CURTAIN:
    case LW_FX_DUAL: SEND(0x0A, 0xE0, 0x02, 0x00, n, speed, pct); break;
    case LW_FX_SEGMENT:
    case LW_FX_E0: {
        uint8_t c[LW_MAX_PACKET - LW_TRANSPORT_HEADER];
        size_t len = 0;
        if (!find_effect(d, &k, id, &hex) || !hex) { /* the callers check first */
            lw_query(p, d, seq);
            return;
        }
        for (; hex[0] && hex[1] && len < sizeof(c); hex += 2) c[len++] = (uint8_t)(nibble(hex[0]) << 4 | nibble(hex[1]));
        c[3] = pct; /* the same places in both commands */
        c[8] = speed;
        send(p, seq, c, (uint8_t)len, k.fx == LW_FX_E0 ? 0x0A : 0x0B);
        break;
    }
    default: SEND_SUM(0x42, n, speed, pct);
    }
}

/* ------------------------------------------------------------------ reports */

static void set_white(lw_state_t *s, int warm, int cool)
{
    int sum = warm + cool;
    s->mode = LW_MODE_WHITE;
    s->white = clamp(sum, 0, 255);
    if (sum > 0) s->kelvin = (uint16_t)(LW_KELVIN_MIN + (LW_KELVIN_MAX - LW_KELVIN_MIN) * cool / sum);
}

/* 81 reports. Where no real report of a kind of light is known, only its power state is used. */
static void read_v1(const lw_dev_t *d, const uint8_t *b, lw_state_t *s)
{
    kind_t k;
    if (!kind(d, &k)) return;
    const uint8_t mode = b[3];
    if (uses_31(d, &k)) {
        if (mode >= LW_EFFECT_FIRST && mode <= LW_EFFECT_LAST) {
            s->mode = LW_MODE_EFFECT;
            s->effect = mode;
            const uint8_t v = d->flags & LW_DEV_VERSION_KNOWN ? d->led_version : d->ble_version;
            s->speed_pct = v >= k.model->scene_e0 ? clamp(b[5], 0, 100) : lw_speed_from_raw(b[5]);
        } else if (mode == 0x61) {
            if (b[9] + b[11] > 0 && b[6] + b[7] + b[8] == 0 && (k.caps & LW_WARM)) {
                set_white(s, b[9], k.caps & LW_COOL ? b[11] : 0);
            } else {
                s->mode = LW_MODE_RGB;
                s->r = b[6];
                s->g = b[7];
                s->b = b[8];
            }
        }
    } else if (k.caps == 0) { /* dimmers: the percentage on a scale of 127 before version 4 */
        if (d->led_version < 4 && mode == 0x61) {
            s->mode = LW_MODE_DIM;
            s->white = clamp(b[6] * 255 / 127, 0, 255);
        }
    } else if (k.caps & LW_RGB) {
        if (mode == 0x61 && (b[4] == 0xF0 || b[4] == 0x01 || b[4] == 0x0B)) {
            s->mode = LW_MODE_RGB;
            s->r = b[6];
            s->g = b[7];
            s->b = b[8];
        } else if (mode == 0x61 && b[4] == 0x0F && (k.caps & LW_COOL)) {
            s->mode = LW_MODE_WHITE;
            s->white = clamp(b[5] * 255 / 100, 0, 255);
            s->kelvin = (uint16_t)(LW_KELVIN_MIN + (LW_KELVIN_MAX - LW_KELVIN_MIN) * clamp(b[9], 0, 100) / 100);
        } else if (mode == 0x25 && k.fx == LW_FX_100) {
            s->mode = LW_MODE_EFFECT;
            s->effect = b[4];
            s->speed_pct = clamp(b[5], 0, 100);
        }
    }
}

static void read_hsv(const uint8_t *b, lw_state_t *s)
{
    int h = (b[0] << 1 | b[1] >> 7) % 360, sat = clamp(b[1] & 0x7F, 0, 100), v = clamp(b[2], 0, 100) * 255 / 100;
    int sector = h / 60, f = h % 60;
    int lo = v * (100 - sat) / 100;
    int down = v * (6000 - sat * f) / 6000, up = v * (6000 - sat * (60 - f)) / 6000;
    const int rgb[6][3] = {{v, up, lo}, {down, v, lo}, {lo, v, up}, {lo, down, v}, {up, lo, v}, {v, lo, down}};
    s->mode = LW_MODE_RGB;
    s->r = (uint8_t)rgb[sector][0];
    s->g = (uint8_t)rgb[sector][1];
    s->b = (uint8_t)rgb[sector][2];
}

/* EA 81 reports. */
static void read_v2(const lw_dev_t *d, const uint8_t *b, size_t n, lw_state_t *s)
{
    kind_t k;
    if (!is_iotbt(d) || !kind(d, &k) || n < 16) return;
    const uint8_t mode = b[7], sub = b[8], speed = clamp(b[9], 0, 100);
    if (k.family == LW_FAM_SEGMENT) {
        /* The colour in these reports is the one before the last command, so it is not used. */
        if (mode == 0x25 && sub == 0x6F && (k.caps & LW_WARM)) {
            s->mode = LW_MODE_WHITE;
            s->white = clamp(b[15] * 255 / 100, 0, 255);
        }
    } else if (k.family == LW_FAM_E0) {
        const bool p100 = d->product_id == 100;
        if ((p100 || d->product_id == 197 || d->product_id == 253) && mode == (p100 ? 0xA3 : 0x24) && sub == 0x14)
            read_hsv(b + 11, s);
    } else if (k.family == LW_FAM_CURTAIN && (mode == 0x67 || (mode == 0x70 && k.fx == LW_FX_DUAL))) {
        s->mode = LW_MODE_EFFECT;
        s->effect = sub;
        s->speed_pct = speed;
    }
}

lw_rx_t lw_read(const lw_dev_t *d, const uint8_t *data, size_t len, lw_state_t *out)
{
    if (is_unified(d)) return lw_parse_notification(data, len, out);
    if (is_ideal(d)) return LW_RX_IGNORED;
    uint8_t buf[LW_MAX_REPORT];
    size_t n = lw_unwrap(data, len, buf, sizeof(buf));
    if (n == 0) return LW_RX_IGNORED;
    lw_state_t s = {.speed_pct = LW_SPEED_UNKNOWN};
    if (buf[0] == 0x81) {
        if (n < 14 || lw_checksum(buf, 13) != buf[13]) return LW_RX_BAD;
        s.on = buf[2] == 0x23;
        read_v1(d, buf, &s);
    } else if (n >= 7 && buf[0] == 0xEA && buf[1] == 0x81) {
        s.on = buf[6] == 0x23;
        read_v2(d, buf, n, &s);
    } else {
        return buf[0] == 0xF0 ? LW_RX_ACK : LW_RX_IGNORED;
    }
    if (s.mode == LW_MODE_EFFECT && !lw_effect_exists(d, s.effect)) s.mode = LW_MODE_UNKNOWN;
    *out = s;
    return LW_RX_STATE;
}

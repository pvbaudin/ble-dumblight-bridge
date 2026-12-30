#include "ideal_led.h"
#include "lednetwf.h"

#include <string.h>

static const char *const EFFECT_NAMES[] = {
    "Seven color cross fade", "Red gradual change",       "Green gradual change",     "Blue gradual change",
    "Yellow gradual change",  "Cyan gradual change",      "Purple gradual change",    "White gradual change",
    "Red/green cross fade",   "Red/blue cross fade",      "Green/blue cross fade",    "Seven color strobe flash",
    "Red strobe flash",       "Green strobe flash",       "Blue strobe flash",        "Yellow strobe flash",
    "Cyan strobe flash",      "Purple strobe flash",      "White strobe flash",       "Seven color jumping change",
};

const char *lw_effect_name(uint8_t effect)
{
    if (effect < LW_EFFECT_FIRST || effect > LW_EFFECT_LAST) return NULL;
    return EFFECT_NAMES[effect - LW_EFFECT_FIRST];
}

uint8_t lw_checksum(const uint8_t *data, size_t len)
{
    uint8_t sum = 0;
    while (len--) sum += *data++;
    return sum;
}

/* ------------------------------------------------------------------ advertisements */

void lw_adv_init(lw_adv_t *out)
{
    memset(out, 0, sizeof(*out));
    out->dev.product_id = LW_PRODUCT_UNKNOWN;
}

static int hex_digit(uint8_t c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

bool lw_prefix(const char *s, const char *upper_prefix)
{
    for (; *upper_prefix; s++, upper_prefix++) {
        char c = *s;
        if (c >= 'a' && c <= 'z') c -= 32;
        if (c != *upper_prefix) return false;
    }
    return true;
}

static bool is_iotbt_name(const char *name) { return lw_prefix(name, "IOTB"); }

static bool name_matches(const char *name)
{
    return lw_prefix(name, "LEDNETWF") || lw_prefix(name, "IOTWF") || is_iotbt_name(name);
}

/* "LEDnetWF" + 2 char generation + 4 hex product id + 6 hex MAC suffix */
static uint16_t product_from_name(const char *name)
{
    if (!lw_prefix(name, "LEDNETWF") || strlen(name) != 20) return LW_PRODUCT_UNKNOWN;
    uint16_t id = 0;
    for (int i = 10; i < 14; i++) {
        int d = hex_digit((uint8_t)name[i]);
        if (d < 0) return LW_PRODUCT_UNKNOWN;
        id = (uint16_t)(id << 4 | d);
    }
    return id;
}

bool lw_adv_parse(const uint8_t *data, size_t len, lw_adv_t *out)
{
    size_t i = 0;
    while (i < len) {
        size_t field = data[i];
        if (field == 0) break; /* early termination, rest is padding */
        if (i + 1 + field > len) break;
        uint8_t type = data[i + 1];
        const uint8_t *v = &data[i + 2];
        size_t vlen = field - 1;

        if (type == 0x09 || (type == 0x08 && out->name[0] == '\0')) {
            size_t n = vlen < sizeof(out->name) - 1 ? vlen : sizeof(out->name) - 1;
            /* Names come from strangers' devices: keep printable ASCII only. */
            for (size_t k = 0; k < n; k++) out->name[k] = (v[k] >= 0x20 && v[k] < 0x7F) ? (char)v[k] : '?';
            out->name[n] = '\0';
        } else if ((type == 0xFF || type == 0x16) && vlen >= 2 + 14 && v[1] >= 0x5A && v[1] <= 0x5C) {
            /* Manufacturer or service data, with the same identity block; the company id or UUID is 0x5Axx-0x5Cxx. */
            const uint8_t *m = v + 2;
            out->has_ident = true;
            out->dev.ble_version = m[1];
            out->dev.product_id = (uint16_t)(m[8] << 8 | m[9]);
            out->dev.fw_version = m[10];
            out->dev.led_version = m[11];
            out->dev.flags |= LW_DEV_VERSION_KNOWN;
            if (type == 0x16) out->dev.flags = (uint8_t)((out->dev.flags & ~LW_DEV_SEGMENT_BIT) |
                                                         (m[13] & 0x08 ? LW_DEV_SEGMENT_BIT : 0));
        }
        if (type == 0xFF) il_adv(v, vlen, &out->dev);
        i += 1 + field;
    }
    if (il_name_matches(out->name)) out->dev.flags |= LW_DEV_IDEAL | LW_DEV_IDEAL_NAME;
    if (out->dev.flags & LW_DEV_IDEAL) return true;
    if (is_iotbt_name(out->name))
        out->dev.flags |= LW_DEV_IOTBT;
    else if (out->dev.product_id == LW_PRODUCT_UNKNOWN)
        out->dev.product_id = product_from_name(out->name);
    return name_matches(out->name) || (out->has_ident && out->name[0] == '\0');
}

/* ------------------------------------------------------------------ commands */

static uint8_t clamp_pct(uint8_t v) { return v > 100 ? 100 : v; }

void lw_frame(lw_packet_t *p, uint8_t seq, const uint8_t *cmd, uint8_t n, uint8_t family)
{
    uint8_t *d = p->data;
    d[0] = 0x00;
    d[1] = seq;
    d[2] = 0x80; /* single complete segment */
    d[3] = 0x00;
    d[4] = 0x00;
    d[5] = n;
    d[6] = n + 1;
    d[7] = family;
    memcpy(d + LW_TRANSPORT_HEADER, cmd, n);
    p->len = LW_TRANSPORT_HEADER + n;
    p->list = false;
}

bool lw_write_part(const lw_packet_t *p, size_t *pos, size_t max, lw_write_t *out)
{
    if (p->list) return il_write_part(p, pos, max, out);
    const size_t len = p->len;
    uint8_t *d = out->data;
    if (*pos >= len) return false;
    out->second = false;
    out->wait = LW_WAIT_NONE;
    if (*pos == 0) {
        const size_t first = len <= max ? len : max;
        memcpy(d, p->data, first);
        if (first < len) {
            d[0] = 0x40;
            d[2] = 0x00;
            d[6] = (uint8_t)(max - LW_TRANSPORT_HEADER + 1);
        }
        out->len = (uint8_t)first;
        *pos = first;
        return true;
    }
    const size_t step = max - 5, index = 1 + (*pos - max) / step;
    const size_t n = len - *pos < step ? len - *pos : step;
    d[0] = 0x40;
    d[1] = p->data[1];
    d[2] = *pos + n == len ? 0x80 : 0x00;
    d[3] = (uint8_t)index;
    d[4] = (uint8_t)n;
    memcpy(d + 5, p->data + *pos, n);
    *pos += n;
    out->len = (uint8_t)(n + 5);
    return true;
}

/* With the checksum. */
static void finish(lw_packet_t *p, uint8_t seq, const uint8_t *cmd, uint8_t n, uint8_t family)
{
    uint8_t b[16];
    memcpy(b, cmd, n);
    b[n] = lw_checksum(cmd, n);
    lw_frame(p, seq, b, n + 1, family);
}

static void unified(lw_packet_t *p, uint8_t seq, uint8_t mode, uint16_t hs, uint8_t b4, uint8_t b5, uint8_t b6,
                    uint32_t fade)
{
    if (fade > LW_FADE_MAX) fade = LW_FADE_MAX;
    const uint8_t cmd[12] = {
        0x3B, mode, hs >> 8, hs & 0xFF, b4, b5, b6, fade >> 16, fade >> 8, fade,
        0x00, 0x00, /* "gradient": any other value makes the lamp drop the command */
    };
    finish(p, seq, cmd, sizeof(cmd), 0x0B);
}

void lw_build_power(lw_packet_t *p, uint8_t seq, bool on, uint32_t fade)
{
    unified(p, seq, on ? 0x23 : 0x24, 0, 0, 0, 0, fade);
}

void lw_build_brightness(lw_packet_t *p, uint8_t seq, uint8_t pct, uint32_t fade)
{
    pct = clamp_pct(pct);
    unified(p, seq, 0x01, 0, pct, 0, pct, fade);
}

void lw_rgb_to_hs(uint8_t r, uint8_t g, uint8_t b, uint16_t *hue, uint8_t *sat)
{
    int max = r > g ? (r > b ? r : b) : (g > b ? g : b);
    int min = r < g ? (r < b ? r : b) : (g < b ? g : b);
    int d = max - min;
    if (d == 0) {
        *hue = 0;
        *sat = 0;
        return;
    }
    int num, base;
    if (max == r) {
        num = g - b;
        base = 0;
    } else if (max == g) {
        num = b - r;
        base = 120;
    } else {
        num = r - g;
        base = 240;
    }
    /* rounded 60 * num / d; the offset keeps the dividend positive */
    int h = base + (60 * num + 60 * d + d / 2) / d - 60;
    *hue = (uint16_t)((h + 360) % 360);
    *sat = (uint8_t)((100 * d + max / 2) / max);
}

void lw_build_rgb(lw_packet_t *p, uint8_t seq, uint8_t r, uint8_t g, uint8_t b, uint8_t pct, uint32_t fade)
{
    uint16_t h;
    uint8_t s;
    lw_rgb_to_hs(r, g, b, &h, &s);
    unified(p, seq, 0xA1, (uint16_t)(h << 7 | s), clamp_pct(pct), 0, 0, fade);
}

void lw_build_white(lw_packet_t *p, uint8_t seq, uint8_t pct, uint32_t fade)
{
    /* Temperature 0 %: the lamp has a single white channel and drives it only there. */
    unified(p, seq, 0xB1, 0, 0, 0, clamp_pct(pct), fade);
}

uint8_t lw_speed_to_raw(uint8_t pct) { return (uint8_t)(1 + ((100 - clamp_pct(pct)) * 30 + 50) / 100); }

uint8_t lw_speed_from_raw(uint8_t raw)
{
    if (raw < 1) raw = 1;
    if (raw > 31) raw = 31;
    return (uint8_t)(((31 - raw) * 100 + 15) / 30);
}

void lw_build_effect(lw_packet_t *p, uint8_t seq, uint8_t effect, uint8_t speed_pct, uint8_t pct)
{
    pct = clamp_pct(pct);
    if (pct == 0) pct = 1; /* 0 would power the lamp off */
    const uint8_t cmd[4] = {0x38, effect, lw_speed_to_raw(speed_pct), pct};
    finish(p, seq, cmd, sizeof(cmd), 0x0B);
}

void lw_build_query(lw_packet_t *p, uint8_t seq)
{
    static const uint8_t cmd[3] = {0x81, 0x8A, 0x8B};
    finish(p, seq, cmd, sizeof(cmd), 0x0A);
}

/* ------------------------------------------------------------------ notifications */

static bool parse_state(const uint8_t *d, size_t len, lw_state_t *out)
{
    if (len < 14 || d[0] != 0x81 || lw_checksum(d, 13) != d[13]) return false;
    lw_state_t s = {
        .on = d[2] == 0x23,
        .r = d[6],
        .g = d[7],
        .b = d[8],
        .white = d[9],
        .speed_pct = lw_speed_from_raw(d[5]),
    };
    if (d[3] >= LW_EFFECT_FIRST && d[3] <= LW_EFFECT_LAST) {
        s.mode = LW_MODE_EFFECT;
        s.effect = d[3];
    } else if (d[3] == 0x61 && d[12] == 0xF0) {
        s.mode = LW_MODE_RGB;
    } else if (d[3] == 0x61 && d[12] == 0x0F) {
        s.mode = LW_MODE_WHITE;
    } /* else unknown, e.g. 0x5A while cross-fading between modes */
    *out = s;
    return true;
}

/* Finds "payload":"<hex>" without a JSON parser; the wrapper is always flat and tiny. */
static size_t json_payload(const uint8_t *d, size_t len, uint8_t *out, size_t cap)
{
    static const char key[] = "\"payload\"";
    const size_t klen = sizeof(key) - 1;
    size_t i = 0;
    while (i + klen <= len && memcmp(d + i, key, klen) != 0) i++;
    if (i + klen > len) return 0;
    i += klen;
    while (i < len && (d[i] == ' ' || d[i] == ':')) i++;
    if (i >= len || d[i++] != '"') return 0;
    size_t n = 0;
    while (i + 1 < len && n < cap) {
        int hi = hex_digit(d[i]), lo = hex_digit(d[i + 1]);
        if (hi < 0 || lo < 0) break;
        out[n++] = (uint8_t)(hi << 4 | lo);
        i += 2;
    }
    return n;
}

size_t lw_unwrap(const uint8_t *data, size_t len, uint8_t *out, size_t cap)
{
    if (len <= LW_TRANSPORT_HEADER) return 0;
    const uint8_t *p = data + LW_TRANSPORT_HEADER;
    size_t n = len - LW_TRANSPORT_HEADER;
    if (p[0] == '{') return json_payload(p, n, out, cap);
    if (n > cap) n = cap;
    memcpy(out, p, n);
    return n;
}

lw_rx_t lw_parse_notification(const uint8_t *data, size_t len, lw_state_t *out)
{
    if (len <= LW_TRANSPORT_HEADER) return LW_RX_BAD;
    uint8_t p[LW_MAX_REPORT];
    size_t n = lw_unwrap(data, len, p, sizeof(p));
    if (n == 0) return LW_RX_IGNORED;
    if (p[0] == 0x81) return parse_state(p, n, out) ? LW_RX_STATE : LW_RX_BAD;
    if (p[0] == 0xF0) return LW_RX_ACK;
    return LW_RX_IGNORED;
}

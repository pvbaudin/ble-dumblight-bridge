/* Follows https://github.com/8none1/idealLED, see THIRD_PARTY.md. Not tried on hardware. */
#include "ideal_led.h"

#include <string.h>

/* ------------------------------------------------------------------ encryption */

/* Every command and answer is one AES-128 block with this key, the same for all lights. */
static const uint8_t KEY[16] = {0x34, 0x52, 0x2A, 0x5B, 0x7A, 0x6E, 0x49, 0x2C,
                                0x08, 0x09, 0x0A, 0x9D, 0x8D, 0x2A, 0x23, 0xF8};

/* A small one of our own: it also has to run in the host tests, and speed does not matter for one block. */
static const uint8_t SBOX[256] = {
    0x63, 0x7C, 0x77, 0x7B, 0xF2, 0x6B, 0x6F, 0xC5, 0x30, 0x01, 0x67, 0x2B, 0xFE, 0xD7, 0xAB, 0x76,
    0xCA, 0x82, 0xC9, 0x7D, 0xFA, 0x59, 0x47, 0xF0, 0xAD, 0xD4, 0xA2, 0xAF, 0x9C, 0xA4, 0x72, 0xC0,
    0xB7, 0xFD, 0x93, 0x26, 0x36, 0x3F, 0xF7, 0xCC, 0x34, 0xA5, 0xE5, 0xF1, 0x71, 0xD8, 0x31, 0x15,
    0x04, 0xC7, 0x23, 0xC3, 0x18, 0x96, 0x05, 0x9A, 0x07, 0x12, 0x80, 0xE2, 0xEB, 0x27, 0xB2, 0x75,
    0x09, 0x83, 0x2C, 0x1A, 0x1B, 0x6E, 0x5A, 0xA0, 0x52, 0x3B, 0xD6, 0xB3, 0x29, 0xE3, 0x2F, 0x84,
    0x53, 0xD1, 0x00, 0xED, 0x20, 0xFC, 0xB1, 0x5B, 0x6A, 0xCB, 0xBE, 0x39, 0x4A, 0x4C, 0x58, 0xCF,
    0xD0, 0xEF, 0xAA, 0xFB, 0x43, 0x4D, 0x33, 0x85, 0x45, 0xF9, 0x02, 0x7F, 0x50, 0x3C, 0x9F, 0xA8,
    0x51, 0xA3, 0x40, 0x8F, 0x92, 0x9D, 0x38, 0xF5, 0xBC, 0xB6, 0xDA, 0x21, 0x10, 0xFF, 0xF3, 0xD2,
    0xCD, 0x0C, 0x13, 0xEC, 0x5F, 0x97, 0x44, 0x17, 0xC4, 0xA7, 0x7E, 0x3D, 0x64, 0x5D, 0x19, 0x73,
    0x60, 0x81, 0x4F, 0xDC, 0x22, 0x2A, 0x90, 0x88, 0x46, 0xEE, 0xB8, 0x14, 0xDE, 0x5E, 0x0B, 0xDB,
    0xE0, 0x32, 0x3A, 0x0A, 0x49, 0x06, 0x24, 0x5C, 0xC2, 0xD3, 0xAC, 0x62, 0x91, 0x95, 0xE4, 0x79,
    0xE7, 0xC8, 0x37, 0x6D, 0x8D, 0xD5, 0x4E, 0xA9, 0x6C, 0x56, 0xF4, 0xEA, 0x65, 0x7A, 0xAE, 0x08,
    0xBA, 0x78, 0x25, 0x2E, 0x1C, 0xA6, 0xB4, 0xC6, 0xE8, 0xDD, 0x74, 0x1F, 0x4B, 0xBD, 0x8B, 0x8A,
    0x70, 0x3E, 0xB5, 0x66, 0x48, 0x03, 0xF6, 0x0E, 0x61, 0x35, 0x57, 0xB9, 0x86, 0xC1, 0x1D, 0x9E,
    0xE1, 0xF8, 0x98, 0x11, 0x69, 0xD9, 0x8E, 0x94, 0x9B, 0x1E, 0x87, 0xE9, 0xCE, 0x55, 0x28, 0xDF,
    0x8C, 0xA1, 0x89, 0x0D, 0xBF, 0xE6, 0x42, 0x68, 0x41, 0x99, 0x2D, 0x0F, 0xB0, 0x54, 0xBB, 0x16,
};

static uint8_t inv_sbox(uint8_t v)
{
    int i = 0;
    while (SBOX[i] != v) i++;
    return (uint8_t)i;
}

static uint8_t mul(uint8_t a, uint8_t b)
{
    uint8_t r = 0;
    for (; b; b >>= 1, a = (uint8_t)(a << 1 ^ (a & 0x80 ? 0x1B : 0)))
        if (b & 1) r ^= a;
    return r;
}

static void add_key(uint8_t s[16], const uint8_t *k)
{
    for (int i = 0; i < 16; i++) s[i] ^= k[i];
}

/* SubBytes and ShiftRows together, or their inverse. */
static void sub_shift(uint8_t s[16], bool encrypt)
{
    uint8_t t[16];
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < 4; r++) {
            if (encrypt)
                t[4 * c + r] = SBOX[s[4 * ((c + r) % 4) + r]];
            else
                t[4 * ((c + r) % 4) + r] = inv_sbox(s[4 * c + r]);
        }
    }
    memcpy(s, t, 16);
}

static void mix(uint8_t s[16], bool encrypt)
{
    static const uint8_t M[2][4] = {{14, 11, 13, 9}, {2, 3, 1, 1}};
    const uint8_t *m = M[encrypt];
    for (int c = 0; c < 4; c++) {
        uint8_t t[4];
        memcpy(t, s + 4 * c, 4);
        for (int r = 0; r < 4; r++) {
            s[4 * c + r] = 0;
            for (int k = 0; k < 4; k++) s[4 * c + r] ^= mul(t[(r + k) % 4], m[k]);
        }
    }
}

void il_aes(const uint8_t key[16], const uint8_t in[16], uint8_t out[16], bool encrypt)
{
    uint8_t w[176], rcon = 1;
    memcpy(w, key, 16);
    for (int i = 16; i < 176; i += 4) {
        uint8_t t[4];
        memcpy(t, w + i - 4, 4);
        if (i % 16 == 0) {
            const uint8_t first = t[0];
            t[0] = SBOX[t[1]] ^ rcon;
            t[1] = SBOX[t[2]];
            t[2] = SBOX[t[3]];
            t[3] = SBOX[first];
            rcon = mul(rcon, 2);
        }
        for (int k = 0; k < 4; k++) w[i + k] = w[i + k - 16] ^ t[k];
    }
    uint8_t s[16];
    memcpy(s, in, 16);
    if (encrypt) {
        add_key(s, w);
        for (int round = 1; round <= 10; round++) {
            sub_shift(s, true);
            if (round < 10) mix(s, true);
            add_key(s, w + 16 * round);
        }
    } else {
        add_key(s, w + 160);
        for (int round = 9; round >= 0; round--) {
            sub_shift(s, false);
            add_key(s, w + 16 * round);
            if (round > 0) mix(s, false);
        }
    }
    memcpy(out, s, 16);
}

/* ------------------------------------------------------------------ devices */

bool il_name_matches(const char *name)
{
    return lw_prefix(name, "ISP-") || lw_prefix(name, "IDL-") || lw_prefix(name, "ULK-");
}

bool il_adv(const uint8_t *v, size_t len, lw_dev_t *d)
{
    if (len >= 5 && memcmp(v, "TR\x00\x61", 4) == 0)
        d->product_id = v[4];
    else if (len >= 4 && memcmp(v, "\xD6\x05" "AT", 4) == 0)
        d->product_id = LW_IDEAL_AT;
    else
        return false;
    d->flags |= LW_DEV_IDEAL;
    return true;
}

il_kind_t il_kind(const lw_dev_t *d)
{
    switch (d->product_id) {
    case 0x0D: case 0x0E: case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: return IL_SCREEN;
    case 0x10: case 0x11: case LW_IDEAL_AT: return IL_STRIP;
    /* a 25 lamp strip, ice bars, railings, "RGB" and "AB" lights: other commands, not known well enough */
    case 0x0F: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17: return IL_NONE;
    case LW_PRODUCT_UNKNOWN: return IL_NONE; /* only the name was seen; the type comes in the scan response */
    default: return d->flags & LW_DEV_IDEAL_NAME ? IL_STRIP : IL_NONE; /* what the vendor's app assumes */
    }
}

/* ------------------------------------------------------------------ commands */

/* A packet is a list of writes: [lw_wait_t] [length] [payload]. */

static void begin(lw_packet_t *p)
{
    p->len = 0;
    p->list = true;
}

static void add(lw_packet_t *p, lw_wait_t wait, const void *payload, uint8_t n)
{
    p->data[p->len] = wait;
    p->data[p->len + 1] = n;
    memcpy(p->data + p->len + 2, payload, n);
    p->len += n + 2;
}

/* Commands are a length, a word in ASCII and its arguments. */
#define CMD(wait, word, ...) \
    do { \
        const uint8_t a_[] = {__VA_ARGS__}; \
        uint8_t c_[16] = {(uint8_t)(sizeof(word) - 1 + sizeof(a_))}; \
        memcpy(c_ + 1, word, sizeof(word) - 1); \
        memcpy(c_ + sizeof(word), a_, sizeof(a_)); \
        add(p, wait, c_, 16); \
    } while (0)

static uint8_t limit(int v, int lo, int hi) { return (uint8_t)(v < lo ? lo : v > hi ? hi : v); }

void il_power(lw_packet_t *p, il_kind_t k, bool on)
{
    begin(p);
    if (k == IL_STRIP)
        CMD(LW_WAIT_NONE, "TURN", on);
    else if (on)
        CMD(LW_WAIT_NONE, "LEDO", 'N', 0); /* the length byte is 6 here too */
    else
        CMD(LW_WAIT_NONE, "LEDO", 'F', 'F');
}

void il_levels(lw_packet_t *p, uint8_t speed_pct, uint8_t pct)
{
    begin(p);
    if (speed_pct != LW_SPEED_UNKNOWN) CMD(LW_WAIT_NONE, "SPEED", limit(speed_pct, 0, 100));
    CMD(LW_WAIT_NONE, "LIGHT", limit(pct, 1, 100));
}

void il_rgb(lw_packet_t *p, il_kind_t k, uint8_t r, uint8_t g, uint8_t b, uint8_t pct)
{
    begin(p);
    if (k == IL_SCREEN) {
        CMD(LW_WAIT_NONE, "COLO", g, r, b);
        CMD(LW_WAIT_NONE, "LIGHT", limit(pct, 1, 100));
        return;
    }
    pct = limit(pct, 5, 100);
    r = (uint8_t)(r * pct / 100);
    g = (uint8_t)(g * pct / 100);
    b = (uint8_t)(b * pct / 100);
    /* A two-colour style, with the same colour twice. */
    CMD(LW_WAIT_NONE, "SGLS", 0, 0, 100, 50, r, g, b, r, g, b, pct);
}

uint16_t il_effect_at(il_kind_t k, int i)
{
    if (k == IL_STRIP) return i < 10 ? i + 1 : 0;
    return i < 8 ? i + 1 : i < 11 ? i + 2 : 0; /* there is no effect 9 */
}

void il_effect(lw_packet_t *p, il_kind_t k, uint16_t id, uint8_t speed_pct, uint8_t pct)
{
    /* The colours the app uses by default. */
    static const uint8_t SCREEN[7][3] = {{255, 0, 0}, {255, 128, 0}, {255, 255, 0}, {0, 255, 0},
                                         {0, 255, 255}, {0, 0, 255}, {128, 0, 255}};
    static const uint8_t STRIP[7][3] = {{255, 0, 0}, {255, 162, 0}, {255, 255, 0}, {0, 255, 0},
                                        {0, 0, 255}, {255, 0, 255}, {255, 255, 255}};
    const uint8_t speed = limit(speed_pct, 0, 100);
    begin(p);
    if (k == IL_SCREEN) {
        for (int i = 0; i < 3; i++) { /* three colours at a time */
            const uint8_t n = i < 2 ? 3 : 1;
            uint8_t c[16] = {14, 'E', 'F', 'F', (uint8_t)id, 7, (uint8_t)(i << 4 | n)};
            memcpy(c + 7, SCREEN[3 * i], 3 * n);
            add(p, LW_WAIT_EFFECT, c, 16);
        }
        CMD(LW_WAIT_NONE, "LIGHT", limit(pct, 1, 100));
        CMD(LW_WAIT_NONE, "SPEED", speed);
        return;
    }
    pct = limit(pct, 5, 100);
    CMD(LW_WAIT_COLOURS_OK, "MULT", (uint8_t)(id % 10), 0, 100, speed, 7, pct);
    uint8_t c[21];
    for (int i = 0; i < 21; i++) c[i] = (uint8_t)(STRIP[i / 3][i % 3] * pct / 100);
    add(p, LW_WAIT_COLOURS_NEXT, c, sizeof(c));
}

/* *pos is the start of an entry, plus 256 for each frame of a colour list that was sent. */
bool il_write_part(const lw_packet_t *p, size_t *pos, size_t max, lw_write_t *out)
{
    size_t at = *pos & 0xFF, frame = *pos >> 8;
    if (at >= p->len) return false;
    const uint8_t *e = p->data + at;
    const uint8_t n = e[1];
    out->wait = (lw_wait_t)e[0];
    out->second = out->wait == LW_WAIT_COLOURS_NEXT;
    if (!out->second) {
        il_aes(KEY, e + 2, out->data, true);
        out->len = 16;
        *pos = at + 2 + n;
        return true;
    }
    /* Colours are not encrypted: [bytes that follow] [frame] [18 or 96 bytes, padded] */
    const size_t chunk = max >= 98 ? 96 : 18, from = frame * chunk;
    const size_t len = n - from < chunk ? n - from : chunk;
    memset(out->data, 0, chunk + 2);
    out->data[0] = (uint8_t)(len + 1);
    out->data[1] = (uint8_t)frame;
    memcpy(out->data + 2, e + 2 + from, len);
    out->len = (uint8_t)(chunk + 2);
    *pos = from + len < n ? at | (frame + 1) << 8 : at + 2 + n;
    return true;
}

lw_ack_t il_ack(lw_wait_t wait, const uint8_t *data, size_t len)
{
    uint8_t a[16];
    if (len != 16) return LW_ACK_NONE;
    il_aes(KEY, data, a, false);
#define IS(text) (a[0] == sizeof(text) - 1 && memcmp(a + 1, text, sizeof(text) - 1) == 0)
    switch (wait) {
    case LW_WAIT_COLOURS_OK: return IS("MULTOK") ? LW_ACK_NEXT : LW_ACK_NONE;
    case LW_WAIT_COLOURS_NEXT: return IS("MULTREOK") ? LW_ACK_NEXT : IS("MULTCPOK") ? LW_ACK_DONE : LW_ACK_NONE;
    case LW_WAIT_EFFECT:
        return memcmp(a + 1, "EFF", 3) == 0 && memcmp(a + 5, "OK", 2) == 0 ? LW_ACK_NEXT : LW_ACK_NONE;
    default: return LW_ACK_NONE;
    }
#undef IS
}

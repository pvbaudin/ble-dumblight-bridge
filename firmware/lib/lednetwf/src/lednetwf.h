/*
 * LEDnetWF / Zengge BLE lights. The first half is the "unified" 0x3B command set of our own lamp (product 0x27); the
 * functions that take an lw_dev_t pick the commands for any supported model (lw_models.c).
 *
 * Pure C with no platform dependencies, so it is unit-tested on the host.
 * Protocol facts come from https://github.com/8none1/lednetwf_ble (see docs/PROTOCOL.md).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LW_SERVICE_UUID 0xFFFF
#define LW_WRITE_UUID 0xFF01
#define LW_NOTIFY_UUID 0xFF02

#define LW_TRANSPORT_HEADER 8
#define LW_MAX_PACKET 128 /* the longest is a segment colour, 95 */
#define LW_MIN_WRITE 24   /* what a link must carry: 8 header + 13 payload, and some */
#define LW_MAX_REPORT 64

#define LW_FADE_DEFAULT_POWER 50 /* 0.5 s, what the vendor app uses */
#define LW_FADE_DEFAULT_LIGHT 100 /* brightness, colour and white: 1 s, as they jump without one */
#define LW_FADE_MAX 0xFFFFFF     /* 24 bit, 10 ms units */

#define LW_EFFECT_FIRST 37
#define LW_EFFECT_LAST 56

#define LW_PRODUCT_UNKNOWN 0xFFFF

#define LW_KELVIN_MIN 2700
#define LW_KELVIN_MAX 6500
#define LW_SPEED_UNKNOWN 0xFF

#define LW_IDEAL_AT 0x100 /* product id for iDeal lights that announce no type; the others use the type as id */

typedef struct {
    uint8_t data[LW_MAX_PACKET];
    uint8_t len;
    bool list; /* iDeal: several writes, see ideal_led.c. Otherwise one frame. */
} lw_packet_t;

/* What to wait for, at most a second, before the next write. */
typedef enum { LW_WAIT_NONE, LW_WAIT_EFFECT, LW_WAIT_COLOURS_OK, LW_WAIT_COLOURS_NEXT } lw_wait_t;
/* DONE: the light wants nothing more of this packet. */
typedef enum { LW_ACK_NONE, LW_ACK_NEXT, LW_ACK_DONE } lw_ack_t;

/* One Bluetooth write. */
typedef struct {
    uint8_t data[LW_MAX_PACKET];
    uint8_t len;
    bool second; /* to the second write characteristic, which only iDeal lights have */
    lw_wait_t wait;
} lw_write_t;

/* ---- models ---- */

enum {
    LW_DEV_IOTBT = 1,         /* named IOTBT...: product ids mean something else there */
    LW_DEV_VERSION_KNOWN = 2, /* the version numbers were seen in an advertisement */
    LW_DEV_SEGMENT_BIT = 4,   /* tells unlisted IOTBT products apart */
    LW_DEV_IDEAL = 8,         /* another protocol and Bluetooth service, see ideal_led.h */
    LW_DEV_IDEAL_NAME = 16,   /* recognised by its name */
};

/* Everything that decides which commands a light understands. */
typedef struct {
    uint16_t product_id; /* LW_PRODUCT_UNKNOWN when not known */
    uint8_t ble_version; /* 0 when not known */
    uint8_t fw_version;
    uint8_t led_version;
    uint8_t flags; /* LW_DEV_... */
} lw_dev_t;

typedef struct {
    bool rgb;
    bool white;      /* one white, brightness only */
    bool color_temp; /* warm to cool white */
    bool effects;
    bool fades; /* honours the fade times */
} lw_caps_t;

bool lw_supported(const lw_dev_t *d);
bool lw_tested(const lw_dev_t *d); /* tried on hardware */
const char *lw_model_name(const lw_dev_t *d);
lw_caps_t lw_caps(const lw_dev_t *d);
/* A colour, white or effect command also switches the light on. Otherwise send a power command first. */
bool lw_colour_switches_on(const lw_dev_t *d);
/* The light answers queries and announces changes. */
bool lw_reports(const lw_dev_t *d);
/* Brightness and effect speed have commands of their own, lw_levels. */
bool lw_has_levels(const lw_dev_t *d);

typedef struct {
    uint16_t id;
    char name[48];
} lw_effect_t;

/* Walks the effects of a light: start with *pos = 0, ends with false. */
bool lw_effect_next(const lw_dev_t *d, int *pos, lw_effect_t *out);
bool lw_effect_exists(const lw_dev_t *d, uint16_t id);

/* ---- advertisements ---- */

typedef struct {
    char name[32]; /* "" when not present */
    lw_dev_t dev;
    bool has_ident; /* the identity block was seen, not only a name */
} lw_adv_t;

/* Parses a raw advertising or scan-response payload into *out, keeping fields it does not find, so both
 * halves can be fed to the same struct. Call lw_adv_init() first. Returns true if *out is a LEDnetWF device. */
void lw_adv_init(lw_adv_t *out);
bool lw_adv_parse(const uint8_t *data, size_t len, lw_adv_t *out);

/* ---- commands for any model ----
 * pct 1-100, speed 0-100 (100 the fastest). Fades are ignored by models that do not have them. */

void lw_power(lw_packet_t *p, const lw_dev_t *d, uint8_t seq, bool on, uint32_t fade);
void lw_rgb(lw_packet_t *p, const lw_dev_t *d, uint8_t seq, uint8_t r, uint8_t g, uint8_t b, uint8_t pct,
            uint32_t fade);
void lw_white(lw_packet_t *p, const lw_dev_t *d, uint8_t seq, uint8_t pct, uint32_t fade);
void lw_color_temp(lw_packet_t *p, const lw_dev_t *d, uint8_t seq, uint16_t kelvin, uint8_t pct);
void lw_brightness(lw_packet_t *p, const lw_dev_t *d, uint8_t seq, uint8_t pct); /* lights without any colour */
void lw_effect(lw_packet_t *p, const lw_dev_t *d, uint8_t seq, uint16_t id, uint8_t speed_pct, uint8_t pct);
void lw_query(lw_packet_t *p, const lw_dev_t *d, uint8_t seq);
/* Speed LW_SPEED_UNKNOWN leaves it as it is. */
void lw_levels(lw_packet_t *p, const lw_dev_t *d, uint8_t speed_pct, uint8_t pct);

/* Part `*pos` onwards of a packet for a link that carries `max` bytes per write (at least LW_MIN_WRITE); most packets
 * fit in one. Start with *pos = 0. False at the end. */
bool lw_write_part(const lw_packet_t *p, size_t *pos, size_t max, lw_write_t *out);
/* What a notification means for the write that asked for `wait`. */
lw_ack_t lw_ack(const lw_dev_t *d, lw_wait_t wait, const uint8_t *data, size_t len);

/* ---- commands of product 0x27 ----
 * `fade` is in 10 ms units, brightness is 0-100 %, `seq` must differ from the previous packet's. */

void lw_build_power(lw_packet_t *p, uint8_t seq, bool on, uint32_t fade);
void lw_build_brightness(lw_packet_t *p, uint8_t seq, uint8_t pct, uint32_t fade);
void lw_build_rgb(lw_packet_t *p, uint8_t seq, uint8_t r, uint8_t g, uint8_t b, uint8_t pct, uint32_t fade);
void lw_build_white(lw_packet_t *p, uint8_t seq, uint8_t pct, uint32_t fade);
void lw_build_effect(lw_packet_t *p, uint8_t seq, uint8_t effect, uint8_t speed_pct, uint8_t pct);
void lw_build_query(lw_packet_t *p, uint8_t seq);

/* The wire speed runs 1 (fastest) to 31 (slowest); ours is 0-100 with 100 the fastest. */
uint8_t lw_speed_to_raw(uint8_t pct);
uint8_t lw_speed_from_raw(uint8_t raw);

/* ---- notifications ---- */

/* DIM is a light with nothing but brightness. In reports UNKNOWN means that only `on` is known. */
typedef enum { LW_MODE_UNKNOWN, LW_MODE_RGB, LW_MODE_WHITE, LW_MODE_EFFECT, LW_MODE_DIM } lw_mode_t;

typedef struct {
    bool on;
    lw_mode_t mode;
    uint8_t r, g, b;   /* as output, i.e. scaled by brightness */
    uint8_t white;     /* 0-255, also in LW_MODE_DIM */
    uint16_t kelvin;   /* white of lights with a colour temperature, else 0 */
    uint16_t effect;   /* valid in LW_MODE_EFFECT */
    uint8_t speed_pct; /* 0-100 or LW_SPEED_UNKNOWN; meaningless in other modes */
} lw_state_t;

typedef enum { LW_RX_IGNORED, LW_RX_STATE, LW_RX_ACK, LW_RX_BAD } lw_rx_t;

/* Decodes one notification, either binary or JSON-wrapped. *out is written only for LW_RX_STATE. */
lw_rx_t lw_read(const lw_dev_t *d, const uint8_t *data, size_t len, lw_state_t *out);
/* The same for product 0x27. */
lw_rx_t lw_parse_notification(const uint8_t *data, size_t len, lw_state_t *out);

/* ---- helpers ---- */

/* Compares without case. */
bool lw_prefix(const char *s, const char *prefix);
uint8_t lw_checksum(const uint8_t *data, size_t len);
/* Adds the transport header. `family`: 0x0A for queries and most IOTBT commands, else 0x0B. */
void lw_frame(lw_packet_t *p, uint8_t seq, const uint8_t *cmd, uint8_t n, uint8_t family);
/* The payload of a notification without header and JSON wrapper. Returns its length, 0 when there is none. */
size_t lw_unwrap(const uint8_t *data, size_t len, uint8_t *out, size_t cap);
void lw_rgb_to_hs(uint8_t r, uint8_t g, uint8_t b, uint16_t *hue, uint8_t *sat);
const char *lw_effect_name(uint8_t effect); /* NULL when out of range */

#ifdef __cplusplus
}
#endif

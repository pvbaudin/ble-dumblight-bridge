/*
 * LEDnetWF / Zengge BLE protocol, "unified" 0x3B command set.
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
#define LW_MAX_PACKET 24 /* largest frame we build: 8 header + 13 payload */

#define LW_FADE_DEFAULT_POWER 50 /* 0.5 s, what the vendor app uses */
#define LW_FADE_DEFAULT_LIGHT 100 /* brightness, colour and white: 1 s, as they jump without one */
#define LW_FADE_MAX 0xFFFFFF     /* 24 bit, 10 ms units */

#define LW_EFFECT_FIRST 37
#define LW_EFFECT_LAST 56

#define LW_PRODUCT_UNKNOWN 0xFFFF

typedef struct {
    uint8_t data[LW_MAX_PACKET];
    uint8_t len;
} lw_packet_t;

/* ---- advertisements ---- */

typedef struct {
    char name[32];       /* "" when not present */
    uint16_t product_id; /* LW_PRODUCT_UNKNOWN when not known */
    uint8_t ble_version; /* 0 when not known */
    uint8_t fw_version;
    uint8_t led_version;
    bool has_mfr;
} lw_adv_t;

/* Parses a raw advertising or scan-response payload into *out, keeping fields it does not find, so both
 * halves can be fed to the same struct. Call lw_adv_init() first. Returns true if *out is a LEDnetWF device. */
void lw_adv_init(lw_adv_t *out);
bool lw_adv_parse(const uint8_t *data, size_t len, lw_adv_t *out);
/* True for devices whose command set this library implements. */
bool lw_supported(uint16_t product_id, uint8_t ble_version);
const char *lw_model_name(uint16_t product_id);

/* ---- commands ----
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

typedef enum { LW_MODE_UNKNOWN, LW_MODE_RGB, LW_MODE_WHITE, LW_MODE_EFFECT } lw_mode_t;

typedef struct {
    bool on;
    lw_mode_t mode;
    uint8_t r, g, b;   /* as output, i.e. scaled by brightness */
    uint8_t white;     /* 0-255 */
    uint8_t effect;    /* valid in LW_MODE_EFFECT */
    uint8_t speed_raw; /* effect speed on the wire scale; meaningless in other modes */
} lw_state_t;

typedef enum { LW_RX_IGNORED, LW_RX_STATE, LW_RX_ACK, LW_RX_BAD } lw_rx_t;

/* Decodes one notification, either binary or JSON-wrapped. *out is written only for LW_RX_STATE. */
lw_rx_t lw_parse_notification(const uint8_t *data, size_t len, lw_state_t *out);

/* ---- helpers ---- */

uint8_t lw_checksum(const uint8_t *data, size_t len);
void lw_rgb_to_hs(uint8_t r, uint8_t g, uint8_t b, uint16_t *hue, uint8_t *sat);
const char *lw_effect_name(uint8_t effect); /* NULL when out of range */

#ifdef __cplusplus
}
#endif

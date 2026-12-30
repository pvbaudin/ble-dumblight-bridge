/*
 * Lights of the "iDeal LED" app: Christmas trees, curtains, strips. Used by lw_models.c for devices with LW_DEV_IDEAL;
 * the rest of the firmware sees no difference. They never report their state.
 */
#pragma once

#include "lednetwf.h"

/* The two command sets, called TYPE1 and TYPE2 by the project this follows. */
typedef enum { IL_NONE, IL_SCREEN, IL_STRIP } il_kind_t;

il_kind_t il_kind(const lw_dev_t *d);
bool il_name_matches(const char *name);
/* Reads the company data of an advertisement (company id included). True if it is one of these lights. */
bool il_adv(const uint8_t *v, size_t len, lw_dev_t *d);

void il_power(lw_packet_t *p, il_kind_t k, bool on);
void il_rgb(lw_packet_t *p, il_kind_t k, uint8_t r, uint8_t g, uint8_t b, uint8_t pct);
void il_effect(lw_packet_t *p, il_kind_t k, uint16_t id, uint8_t speed_pct, uint8_t pct);
/* Only for IL_SCREEN: brightness, and speed when it is not LW_SPEED_UNKNOWN. */
void il_levels(lw_packet_t *p, uint8_t speed_pct, uint8_t pct);
/* The number of an effect as in the vendor's app for position i of the list, 0 at the end. */
uint16_t il_effect_at(il_kind_t k, int i);

bool il_write_part(const lw_packet_t *p, size_t *pos, size_t max, lw_write_t *out);
lw_ack_t il_ack(lw_wait_t wait, const uint8_t *data, size_t len);

/* AES-128, one block. Exposed for the tests. */
void il_aes(const uint8_t key[16], const uint8_t in[16], uint8_t out[16], bool encrypt);

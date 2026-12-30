/* Persistent list of added lights (NVS). */
#pragma once

#include "ble_manager.h"

typedef struct {
    uint8_t addr[6]; /* NimBLE order: least significant byte first */
    uint8_t addr_type;
    char name[NAME_LEN];
    uint16_t product_id;
    uint8_t ble_version, fw_version, led_version;
} stored_light_t;

int light_store_load(stored_light_t out[MAX_LIGHTS]);
esp_err_t light_store_save(const stored_light_t *lights, int count);

/* Identity, name and lifecycle of the bridge itself. */
#pragma once

#include <stdatomic.h>
#include <stdint.h>

#include "light_core.h"

typedef struct {
    char id[ID_LEN];   /* Wi-Fi MAC */
    char hostname[32]; /* ble-dumblight-bridge-xxxxxx */
    char ap_ssid[33];  /* BLE-Dumblight-Bridge-XXXXXX */
    char name[NAME_LEN];
    atomic_bool hue; /* pretend to be a Philips Hue bridge, for Alexa */
} device_t;

extern device_t g_device;

void device_init(void);
void device_set_name(const char *name);
void device_set_hue(bool on);
const char *device_version(void);
const char *device_reset_reason(void);
void device_restart_soon(void); /* leaves time to answer the request that asked for it */
void device_factory_reset(void);

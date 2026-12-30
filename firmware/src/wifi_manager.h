/*
 * Station connection plus the setup access point ("portal"). Behaviour is specified in docs/API.md,
 * section "Wi-Fi provisioning".
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
    bool portal;    /* access point is up */
    bool station;   /* a network is stored or being tried */
    bool connected; /* station has an address */
    char ssid[33];
    char ip[16];
    int8_t rssi;
    const char *last_error; /* "", "auth", "not_found", "timeout" */
} wifi_status_t;

typedef struct {
    char ssid[33];
    int8_t rssi;
    bool secure;
} wifi_network_t;

typedef void (*wifi_listener_t)(void); /* something in wifi_status() changed */

esp_err_t wifi_start(const char *hostname, const char *ap_ssid, wifi_listener_t listener);
void wifi_status(wifi_status_t *out);
bool wifi_provisioned(void);
/* Tries the network and stores it once it has worked. ESP_ERR_INVALID_ARG for impossible credentials. */
esp_err_t wifi_try(const char *ssid, const char *password);
void wifi_forget(void);
/* Opens the setup portal next to the current connection for 10 minutes, e.g. to move to another network. */
void wifi_open_portal(void);
/* Blocks for a few seconds. Returns the number of networks, or -1 when the radio is busy connecting. */
int wifi_scan(wifi_network_t *out, int max);
/* Makes the router look dead, to test the recovery. */
void wifi_mute(bool on);

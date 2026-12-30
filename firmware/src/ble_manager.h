/*
 * Owns every BLE link. One FreeRTOS task runs the per-light state machines; NimBLE callbacks only post
 * events to it, and the functions below may be called from any task.
 */
#pragma once

#include "esp_err.h"
#include "light_core.h"

typedef enum { IDENT_CONNECTING, IDENT_BLINKING, IDENT_DONE, IDENT_FAILED } ident_status_t;

typedef enum { BLE_EVT_LIGHTS, BLE_EVT_SCAN, BLE_EVT_IDENTIFY } ble_evt_t;
/* Called from the manager task, without its lock held. id/status are only meaningful for BLE_EVT_IDENTIFY. */
typedef void (*ble_listener_t)(ble_evt_t evt, const char *id, ident_status_t status);

esp_err_t ble_manager_start(ble_listener_t listener);

int ble_lights(light_view_t out[MAX_LIGHTS]);
bool ble_light(const char *id, light_view_t *out);
/* The light must have been seen by a scan since boot. ESP_ERR_NOT_FOUND, ESP_ERR_INVALID_STATE (already added),
 * ESP_ERR_NO_MEM (no free slot) or ESP_ERR_NOT_SUPPORTED. */
esp_err_t ble_light_add(const char *id, const char *name, light_view_t *out);
esp_err_t ble_light_rename(const char *id, const char *name, light_view_t *out);
esp_err_t ble_light_remove(const char *id);
/* ESP_ERR_INVALID_STATE when offline, ESP_ERR_NOT_FINISHED while it is being identified, ESP_ERR_INVALID_ARG when
 * the light cannot do this (light_req_check on out->dev says why). */
esp_err_t ble_light_request(const char *id, const light_req_t *req, light_view_t *out);
/* ESP_ERR_NOT_FINISHED when another identify is running. */
esp_err_t ble_identify(const char *id);

void ble_scan(uint32_t duration_ms);
bool ble_scanning(void);
int ble_found(found_view_t out[MAX_FOUND]); /* strongest first */

/* Development aid: sends an unframed command (checksum and header are added) to a connected light. */
esp_err_t ble_raw(const char *id, const uint8_t *cmd, size_t len);
/* Prints every notification received from a light on the console. */
void ble_trace(bool on);
/* Drops the link as if it had been lost, to test reconnecting. */
esp_err_t ble_drop(const char *id);

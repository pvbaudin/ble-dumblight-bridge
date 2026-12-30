/* Web UI, REST API and WebSocket push (docs/API.md). */
#pragma once

#include "ble_manager.h"
#include "esp_err.h"

esp_err_t http_api_start(void);

/* Something changed: push it to WebSocket clients soon. Callable from any task. */
void http_push_lights(void);
void http_push_scan(void);
void http_push_info(void);
void http_push_identify(const char *id, ident_status_t status);

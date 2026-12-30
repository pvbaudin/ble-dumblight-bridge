/* Announces the bridge as _dumblight._tcp so Home Assistant finds it. */
#pragma once
#include "esp_err.h"
esp_err_t mdns_service_start(void);
void mdns_service_update(void); /* after a rename */
